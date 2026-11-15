#pragma once

#include "dgc/trace.hpp"

#include <array>
#include <map>

namespace dgc {

using Bytes = std::vector<std::uint8_t>;

class ModelError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

enum class CacheState { I, S, M };
enum class DirectoryState { U, S, M };
// Dual-mode line-table victims are SplitReplacement; DirectoryReplacement covers
// every other directory victim.
enum class Cause { Coherence, CacheReplacement, DirectoryReplacement, SplitReplacement };
enum class DataSource { None, Memory, Cache };
// Region mode's single table is the region table; dual mode has both.
enum class DirectoryTable { Line, Region };

// Logical accepted/completed work, not simulated ready/valid cycles. Byte
// payloads live in cache/memory snapshots, not duplicated in the event log.
enum class EventKind {
    ReadHit, WriteHit, DataMiss, PermissionMiss,
    GetS, GetM, PutS, PutM, ProbeS, ProbeI, ProbeData, ProbeDone,
    MemRead, MemData, MemWrite, MemAck, GrantS, GrantM,
    ReleaseAck, Commit, CommitAck, Invalidate, Downgrade, DirtyWriteback,
    DirectoryAllocate, DirectoryFree, DirectoryEvict,
    // Dual mode, at Commit: Split names the requester; PresenceTransfer names the
    // owner whose presence bit became the new line entry's M state.
    Split, PresenceTransfer
};

struct TransactionKey {
    std::uint32_t requester{};
    std::uint32_t id{};
};

struct Event {
    EventKind kind{};
    Cause cause{Cause::Coherence};
    std::uint32_t agent{}; // Cache participant; memory events name the requester.
    std::uint64_t line{}; // Aligned byte address, including replacement victims.
    std::optional<TransactionKey> transaction; // Absent for local cache outcomes.
    DataSource data_source{DataSource::None}; // Origin of data, where applicable.
    std::uint64_t target_line{}; // Triggering target, distinct from a probed/victim line.
    DirectoryTable table{DirectoryTable::Line}; // Set on DirectoryAllocate/Free/Evict.
};

struct StepResult {
    std::uint32_t seq{};
    std::uint32_t agent{};
    Op op{};
    Bytes read_bytes; // Address order; empty for writes and HANDOFF.
    std::vector<Event> events;
};

struct CacheLine {
    CacheState state{CacheState::I};
    bool dirty{};
    std::uint64_t line{};
    Bytes data;
};

struct CacheSnapshot {
    std::vector<CacheLine> slots;
    std::size_t next_slot{};
};

struct DirectoryEntry {
    bool valid{}; // Invalid and valid U are distinct.
    std::uint64_t base{}; // Base address of the tracked unit, which is one line in line and dual modes.
    DirectoryState state{DirectoryState::U};
    std::uint32_t mask{};
};

// Dual mode: a set presence bit means the owner holds that line in M and no
// line entry tracks it, so the entry needs no state or sharer mask.
struct RegionEntry {
    bool valid{};
    std::uint64_t base{};
    std::uint32_t owner{};
    std::vector<bool> presence; // One bit per line in address order; always R bits.
};

struct ModelSnapshot {
    std::array<CacheSnapshot, agent_count> caches;
    std::vector<DirectoryEntry> directory; // The line table in dual mode.
    std::size_t directory_next_slot{};
    std::vector<RegionEntry> dual_regions; // Empty outside dual mode.
    std::size_t dual_region_next_slot{};
    std::map<std::uint64_t, Bytes> memory; // Absent lines contain zeroes.
    // Wraps at 2^32, like the RTL's counter; no trace comes close.
    std::array<std::uint32_t, agent_count> next_transaction_id{};
    std::uint64_t next_seq{};
};

// Checks cache permissions and directory/memory agreement after each operation.
// The runner separately checks data against the trace writes with ByteScoreboard.
void validate_snapshot(const Config&, const ModelSnapshot&);

class CoherenceModel {
public:
    explicit CoherenceModel(const Config&);
    // Cold reset discards dirty data; a runner must reset its scoreboard/counters too.
    void reset();
    // InputError before mutation for malformed/out-of-order records. ModelError
    // aborts the run on internal failure; apply/snapshot then require reset.
    // READ expectations are checked by the runner, not by this protocol core.
    // validate_state = false skips the invariant check after the record; replay
    // does that only between its full checks, which validate the same state.
    StepResult apply(const TraceRecord&, bool validate_state = true);
    // Valid until the next apply() or reset(); copy it to keep it longer.
    const ModelSnapshot& snapshot() const;

private:
    struct Transaction {
        TransactionKey key;
        std::uint64_t unit;
        std::uint64_t line;
        Cause cause;
    };

    Config config_;
    ModelSnapshot state_;
    bool failed_{true};

    std::size_t find_cache(std::uint32_t agent, std::uint64_t line) const;
    std::uint64_t unit_base(std::uint64_t line) const;
    std::uint64_t region_base(std::uint64_t line) const;
    std::size_t find_directory(std::uint64_t unit) const;
    std::size_t find_region(std::uint64_t base) const;
    Transaction request(std::uint32_t agent, std::uint64_t line, EventKind kind,
                        Cause cause, StepResult& result);
    void emit(StepResult&, EventKind, std::uint32_t agent, std::uint64_t line,
              const Transaction&, DataSource source = DataSource::None,
              DirectoryTable table = DirectoryTable::Line) const;
    Bytes memory_read(const Transaction&, StepResult&);
    void writeback(const CacheLine&, std::uint32_t agent, const Transaction&, StepResult&);
    void probe(std::uint32_t agent, std::uint64_t unit, bool invalidate,
               const Transaction&, StepResult&);
    void clear_presence(RegionEntry&, std::uint64_t line, const Transaction&, StepResult&);
    void release(std::uint32_t agent, std::size_t slot, StepResult&);
    std::size_t allocate_cache(std::uint32_t agent, StepResult&);
    std::size_t allocate_directory(const Transaction&, StepResult&);
    std::size_t allocate_region(const Transaction&, StepResult&);
    void access(CacheLine&, const TraceRecord&, StepResult&);
};

} // namespace dgc
