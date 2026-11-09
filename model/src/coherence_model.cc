#include "dgc/coherence_model.hpp"

#include <algorithm>

namespace dgc {
namespace {

template<class Slot, class Invalid>
std::size_t choose_slot(const std::vector<Slot>& slots, std::size_t next, Invalid invalid) {
    auto index = next;
    for (std::size_t examined = 0; examined < slots.size(); ++examined) {
        if (invalid(slots[index])) return index;
        if (++index == slots.size()) index = 0;
    }
    return next;
}

std::size_t following(std::size_t slot, std::size_t capacity) {
    return slot + 1 == capacity ? 0 : slot + 1;
}

std::uint32_t bit(std::uint32_t agent) { return std::uint32_t{1} << agent; }

std::string context(const TraceRecord& r) {
    return "seq " + std::to_string(r.seq) + " agent " + std::to_string(r.agent) +
           " address " + std::to_string(r.address) + ": ";
}

} // namespace

CoherenceModel::CoherenceModel(const Config& config) : config_(config) {
    validate_config(config_);
    if (config_.mode != Mode::Line && config_.mode != Mode::Region)
        throw InputError("CoherenceModel supports only line and region modes");
    reset();
}

void CoherenceModel::reset() {
    failed_ = true;
    try {
        ModelSnapshot fresh;
        const auto directory_entries = config_.mode == Mode::Line
            ? config_.directory_line_entries : config_.directory_region_entries;
        if (config_.cache_lines_per_agent > fresh.caches[0].slots.max_size() ||
            directory_entries > fresh.directory.max_size() ||
            config_.line_bytes > Bytes{}.max_size())
            throw ModelError("configured geometry exceeds host container capacity");
        for (auto& cache : fresh.caches)
            cache.slots.resize(static_cast<std::size_t>(config_.cache_lines_per_agent));
        fresh.directory.resize(static_cast<std::size_t>(directory_entries));
        state_ = std::move(fresh);
        failed_ = false;
    } catch (const std::exception& e) {
        throw ModelError(std::string("cold reset failed: ") + e.what());
    }
}

ModelSnapshot CoherenceModel::snapshot() const {
    if (failed_) throw ModelError("run aborted; cold reset required before snapshot");
    return state_;
}

std::size_t CoherenceModel::find_cache(std::uint32_t agent, std::uint64_t line) const {
    const auto& slots = state_.caches[agent].slots;
    for (std::size_t i = 0; i < slots.size(); ++i)
        if (slots[i].state != CacheState::I && slots[i].line == line) return i;
    return slots.size();
}

std::uint64_t CoherenceModel::unit_base(std::uint64_t line) const {
    const auto bytes = config_.line_bytes * (config_.mode == Mode::Line ? 1 : config_.region_lines);
    return line - line % bytes;
}

std::size_t CoherenceModel::find_directory(std::uint64_t unit) const {
    for (std::size_t i = 0; i < state_.directory.size(); ++i)
        if (state_.directory[i].valid && state_.directory[i].base == unit) return i;
    return state_.directory.size();
}

void CoherenceModel::emit(StepResult& result, EventKind kind, std::uint32_t agent,
                          std::uint64_t line, const Transaction& tx, DataSource source) const {
    result.events.push_back({kind, tx.cause, agent, line, tx.key, source, tx.line});
}

CoherenceModel::Transaction CoherenceModel::request(std::uint32_t agent, std::uint64_t line,
                                                    EventKind kind, Cause cause, StepResult& result) {
    Transaction tx{{agent, state_.next_transaction_id[agent]++}, unit_base(line), line, cause};
    emit(result, kind, agent, line, tx, kind == EventKind::PutM ? DataSource::Cache : DataSource::None);
    return tx;
}

Bytes CoherenceModel::memory_read(const Transaction& tx, StepResult& result) {
    emit(result, EventKind::MemRead, tx.key.requester, tx.line, tx);
    const auto found = state_.memory.find(tx.line);
    Bytes data = found == state_.memory.end()
        ? Bytes(static_cast<std::size_t>(config_.line_bytes), 0) : found->second;
    emit(result, EventKind::MemData, tx.key.requester, tx.line, tx, DataSource::Memory);
    return data;
}

void CoherenceModel::writeback(const CacheLine& line, std::uint32_t agent,
                               const Transaction& tx, StepResult& result) {
    emit(result, EventKind::DirtyWriteback, agent, line.line, tx, DataSource::Cache);
    emit(result, EventKind::MemWrite, tx.key.requester, line.line, tx, DataSource::Cache);
    state_.memory[line.line] = line.data;
    emit(result, EventKind::MemAck, tx.key.requester, line.line, tx);
}

void CoherenceModel::probe(std::uint32_t agent, std::uint64_t unit, bool invalidate,
                           const Transaction& tx, StepResult& result) {
    emit(result, invalidate ? EventKind::ProbeI : EventKind::ProbeS, agent, unit, tx);
    auto& cache = state_.caches[agent];
    std::vector<std::size_t> matching;
    for (std::size_t index = 0; index < cache.slots.size(); ++index)
        if (cache.slots[index].state != CacheState::I && unit_base(cache.slots[index].line) == unit)
            matching.push_back(index);
    std::sort(matching.begin(), matching.end(), [&](std::size_t a, std::size_t b) {
        return cache.slots[a].line < cache.slots[b].line;
    });
    for (const auto index : matching) {
        auto& slot = cache.slots[index];
        const auto line = slot.line;
        if (slot.dirty) {
            emit(result, EventKind::ProbeData, agent, line, tx, DataSource::Cache);
            writeback(slot, agent, tx, result);
        }
        if (invalidate) {
            slot = CacheLine{};
            emit(result, EventKind::Invalidate, agent, line, tx);
        } else {
            if (slot.state == CacheState::M) emit(result, EventKind::Downgrade, agent, line, tx);
            slot.state = CacheState::S;
            slot.dirty = false;
        }
    }
    // Even an absent copy responds; the requester's transaction key is echoed.
    emit(result, EventKind::ProbeDone, agent, unit, tx);
}

void CoherenceModel::release(std::uint32_t agent, std::size_t index, StepResult& result) {
    auto& slot = state_.caches[agent].slots[index];
    const auto line = slot.line;
    const auto tx = request(agent, line, slot.dirty ? EventKind::PutM : EventKind::PutS,
                            Cause::CacheReplacement, result);
    const auto dir_index = find_directory(tx.unit);
    if (dir_index == state_.directory.size()) throw ModelError("release has no directory coverage");
    auto& entry = state_.directory[dir_index];
    if ((entry.mask & bit(agent)) == 0) throw ModelError("releasing agent is not registered");
    if (slot.dirty) writeback(slot, agent, tx, result);
    bool last_line = true;
    const auto& slots = state_.caches[agent].slots;
    for (std::size_t other = 0; other < slots.size(); ++other)
        if (other != index && slots[other].state != CacheState::I &&
            unit_base(slots[other].line) == tx.unit) last_line = false;
    if (last_line) {
        entry.mask &= ~bit(agent);
        if (entry.mask == 0) {
            entry = DirectoryEntry{};
            emit(result, EventKind::DirectoryFree, agent, tx.unit, tx);
        }
    }
    emit(result, EventKind::ReleaseAck, agent, line, tx);
    // Keep victim bytes until the release is acknowledged.
    slot = CacheLine{};
    emit(result, EventKind::Invalidate, agent, line, tx);
}

std::size_t CoherenceModel::allocate_cache(std::uint32_t agent, StepResult& result) {
    auto& cache = state_.caches[agent];
    const auto index = choose_slot(cache.slots, cache.next_slot,
                                   [](const CacheLine& slot) { return slot.state == CacheState::I; });
    if (cache.slots[index].state != CacheState::I) release(agent, index, result);
    cache.next_slot = following(index, cache.slots.size());
    return index;
}

std::size_t CoherenceModel::allocate_directory(const Transaction& tx, StepResult& result) {
    const auto found = find_directory(tx.unit);
    if (found != state_.directory.size()) return found;
    const auto index = choose_slot(state_.directory, state_.directory_next_slot,
                                   [](const DirectoryEntry& entry) { return !entry.valid; });
    auto& entry = state_.directory[index];
    if (entry.valid) {
        const Transaction victim_tx{tx.key, entry.base, tx.line, Cause::DirectoryReplacement};
        for (std::uint32_t agent = 0; agent < agent_count; ++agent)
            if (entry.mask & bit(agent)) probe(agent, entry.base, true, victim_tx, result);
        emit(result, EventKind::DirectoryEvict, tx.key.requester, entry.base, victim_tx);
    }
    entry = {true, tx.unit, DirectoryState::U, 0};
    emit(result, EventKind::DirectoryAllocate, tx.key.requester, tx.unit, tx);
    state_.directory_next_slot = following(index, state_.directory.size());
    return index;
}

void CoherenceModel::access(CacheLine& slot, const TraceRecord& r, StepResult& result) {
    const auto offset = static_cast<std::size_t>(r.address - slot.line);
    const auto size = static_cast<std::size_t>(r.size);
    if (r.op == Op::Read) {
        result.read_bytes.assign(slot.data.begin() + offset, slot.data.begin() + offset + size);
    } else {
        if (slot.state != CacheState::M) throw ModelError("store lacks M permission");
        for (std::size_t i = 0; i < size; ++i)
            slot.data[offset + i] = static_cast<std::uint8_t>(*r.value >> (8 * i));
        slot.dirty = true;
    }
}

StepResult CoherenceModel::apply(const TraceRecord& r) {
    if (failed_) throw ModelError(context(r) + "run aborted; cold reset required");
    try {
        validate_record(r, config_);
        if (r.seq != state_.next_seq) throw InputError("seq: expected " + std::to_string(state_.next_seq));
    } catch (const InputError& e) {
        throw InputError(context(r) + e.what());
    }

    StepResult result{r.seq, r.agent, r.op, {}, {}};
    try {
        if (r.op != Op::Handoff) {
            const auto line = r.address - r.address % config_.line_bytes;
            auto& cache = state_.caches[r.agent];
            auto index = find_cache(r.agent, line);
            const bool present = index != cache.slots.size();
            const bool hit = present && (r.op == Op::Read || cache.slots[index].state == CacheState::M);
            const auto outcome = hit ? (r.op == Op::Read ? EventKind::ReadHit : EventKind::WriteHit)
                                     : (present ? EventKind::PermissionMiss : EventKind::DataMiss);
            result.events.push_back({outcome, Cause::Coherence, r.agent, line, std::nullopt, DataSource::None});
            if (hit) {
                access(cache.slots[index], r, result);
            } else {
                if (!present) index = allocate_cache(r.agent, result);
                const bool writing = r.op == Op::Write;
                const auto tx = request(r.agent, line, writing ? EventKind::GetM : EventKind::GetS,
                                        Cause::Coherence, result);
                auto& entry = state_.directory[allocate_directory(tx, result)];
                auto proposed = entry; // Publish the new permissions only at Commit.
                CacheState grant = CacheState::S;
                if (writing) {
                    for (std::uint32_t other = 0; other < agent_count; ++other)
                        if (other != r.agent && (entry.mask & bit(other))) probe(other, tx.unit, true, tx, result);
                    proposed.state = DirectoryState::M;
                    proposed.mask = bit(r.agent);
                    grant = CacheState::M;
                } else if (entry.state == DirectoryState::M && entry.mask == bit(r.agent)) {
                    // Conservative owner without data: its prior release/writeback
                    // already completed, so memory supplies a missing line.
                    grant = CacheState::M;
                } else {
                    if (entry.state == DirectoryState::M)
                        for (std::uint32_t other = 0; other < agent_count; ++other)
                            if (entry.mask & bit(other)) probe(other, tx.unit, false, tx, result);
                    proposed.state = DirectoryState::S;
                    proposed.mask |= bit(r.agent);
                }
                auto data = memory_read(tx, result); // All dirty probes finished first.
                emit(result, grant == CacheState::M ? EventKind::GrantM : EventKind::GrantS,
                     r.agent, line, tx, DataSource::Memory);
                if (writing && entry.state == DirectoryState::S && (entry.mask & bit(r.agent))) {
                    // The coarse GrantM covers the requester's existing clean
                    // copies too; they must agree with the new exclusive unit.
                    for (auto& slot : cache.slots)
                        if (slot.state == CacheState::S && unit_base(slot.line) == tx.unit)
                            slot.state = CacheState::M;
                }
                cache.slots[index] = {grant, false, line, std::move(data)};
                access(cache.slots[index], r, result);
                emit(result, EventKind::Commit, r.agent, line, tx);
                entry = proposed;
                emit(result, EventKind::CommitAck, r.agent, line, tx);
            }
        }
        ++state_.next_seq;
        validate_snapshot(config_, state_);
        return result;
    } catch (const std::exception& e) {
        failed_ = true;
        std::string transaction;
        for (auto it = result.events.rbegin(); it != result.events.rend(); ++it)
            if (it->transaction) {
                transaction = "transaction " + std::to_string(it->transaction->requester) + ":" +
                              std::to_string(it->transaction->id) + ": ";
                break;
            }
        throw ModelError(context(r) + transaction + e.what());
    }
}

} // namespace dgc
