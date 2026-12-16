#!/usr/bin/env python3
"""Tests for compare_modes.py: storage bits, budget selection, expansion, aggregation.

Run by `make model-test`. Aggregation uses a fake result set, so no model run is
needed; `make compare` with the tiny experiment is the end-to-end check.
"""

import contextlib
import csv
import io
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))

import compare_modes as cm  # noqa: E402

DEFAULT = cm.read_flat_config(ROOT / "configs/default.yml")
SMALL = cm.read_flat_config(ROOT / "configs/workloads/workloads-small.yml")
FLAT_LINE = re.compile(r"^(#.*|[a-z0-9_]+: ([0-9]+|[a-z][a-z0-9_]*))$")


class TrackingBitsTest(unittest.TestCase):
    def test_metrics_example(self):
        # docs/metrics.md, one set per table, by hand: line 16 * (1 + 26 + 2 + 2) = 496,
        # region 4 * (1 + 24 + 2 + 2) = 116, dual 496 + 4 * (1 + 24 + 1 + 4) = 616.
        self.assertEqual([cm.tracking_bits(dict(DEFAULT, mode=m)) for m in cm.MODES],
                         [496, 116, 616])

    def test_owner_bypass_storage(self):
        # docs/metrics.md, Owner bypass storage: g = 2 makes dual 616 + 4 * 2 = 624; a 16-entry,
        # one-set table is 16 * (1 + 24) = 400 bits per agent, 800 for two. Off, both are as before.
        bypass = dict(DEFAULT, mode="dual", owner_bypass_entries=16, owner_bypass_ways=16)
        self.assertEqual((cm.tracking_bits(bypass), cm.bypass_table_bits(bypass)), (624, 800))
        # Four sets of four drop 2 tag bits: 2 * 16 * (1 + 22).
        self.assertEqual(cm.bypass_table_bits(dict(bypass, owner_bypass_ways=4)), 736)
        self.assertEqual(cm.bypass_table_bits(dict(DEFAULT, mode="dual")), 0)
        self.assertEqual((cm.tracking_bits(dict(bypass, mode="line")), cm.bypass_table_bits(dict(bypass, mode="line"))),
                         (496, 0))

    def test_region_buffer_storage(self):
        # docs/metrics.md, Region buffer storage: the directory is unchanged (116 bits); a 16-entry,
        # one-set table adds a permission bit, 16 * (2 + 24) = 416 bits per agent, 832 for two.
        # Sectored entries leave the table inactive.
        buffer = dict(DEFAULT, mode="region", owner_bypass_entries=16, owner_bypass_ways=16)
        self.assertEqual((cm.tracking_bits(buffer), cm.bypass_table_bits(buffer)), (116, 832))
        self.assertEqual(cm.bypass_table_bits(dict(buffer, owner_bypass_ways=4)), 2 * 16 * (2 + 22))
        self.assertEqual(cm.bypass_table_bits(dict(buffer, region_entry="sectored")), 0)
        self.assertEqual(cm.bypass_table_bits(dict(DEFAULT, mode="region")), 0)

    def test_region_buffer_budgets(self):
        # Budget 496 at L = 16; a coarse region entry is 29 bits. region and region_buffer get 17
        # entries; charged with 2 * 4 * 26 = 208 table bits, the region table gets 288 bits: 9 entries.
        base = dict(DEFAULT, owner_bypass_entries=4, owner_bypass_ways=4)
        _, region = cm.budget_capacities(base, "region", 16)
        self.assertEqual((region["directory_region_entries"], region["owner_bypass_entries"]), (17, 0))
        _, buffer = cm.budget_capacities(base, "region_buffer", 16)
        self.assertEqual((buffer["mode"], buffer["region_entry"], buffer["directory_region_entries"],
                          buffer["owner_bypass_entries"], cm.bypass_table_bits(buffer)), ("region", "coarse", 17, 4, 208))
        _, charged = cm.budget_capacities(base, "region_buffer_charged", 16)
        self.assertEqual(charged["directory_region_entries"], 9)
        self.assertLessEqual(cm.tracking_bits(charged) + cm.bypass_table_bits(charged), 496)
        with self.assertRaises(ValueError):
            cm.budget_capacities(DEFAULT, "region_buffer", 16)  # no table named
        with self.assertRaises(ValueError):  # 2 * 16 * 26 = 832 bits leave no region entry
            cm.budget_capacities(dict(base, owner_bypass_entries=16, owner_bypass_ways=16), "region_buffer_charged", 16)

    def test_bypass_budgets(self):
        # Budget 496 at L = 16. Each dual table gets 248 bits; with g a dual region entry costs 32,
        # so 7 entries, not 8. Charged with 2 * 4 * 25 = 200 table bits, each table gets 148:
        # 4 line entries of 31 bits and 4 region entries of 32.
        base = dict(DEFAULT, owner_bypass_entries=4, owner_bypass_ways=4)
        budget, dual = cm.budget_capacities(base, "dual", 16)
        self.assertEqual((budget, dual["directory_region_entries"], dual["owner_bypass_entries"]), (496, 8, 0))
        _, bypass = cm.budget_capacities(base, "dual_bypass", 16)
        self.assertEqual((bypass["mode"], bypass["directory_line_entries"], bypass["directory_region_entries"],
                          bypass["owner_bypass_entries"]), ("dual", 8, 7, 4))
        _, charged = cm.budget_capacities(base, "dual_bypass_charged", 16)
        self.assertEqual((charged["directory_line_entries"], charged["directory_region_entries"]), (4, 4))
        self.assertLessEqual(cm.tracking_bits(charged) + cm.bypass_table_bits(charged), budget)
        with self.assertRaises(ValueError):
            cm.budget_capacities(DEFAULT, "dual_bypass", 16)  # no table named
        with self.assertRaises(ValueError):
            cm.budget_capacities(dict(base, owner_bypass_entries=64, owner_bypass_ways=64), "dual_bypass_charged", 16)

    def test_resync_storage_and_budgets(self):
        # docs/metrics.md, Probe filter storage: the resync's g = 1 makes the example dual 616 + 4 = 620.
        # At budget 496 each table gets 248 bits and a region entry costs 31, so 8 of each; charged
        # with the same 200 table bits as dual_bypass_charged, each table gets 148: 4 and 4.
        bypass = dict(DEFAULT, mode="dual", owner_bypass_entries=16, owner_bypass_ways=16)
        self.assertEqual(cm.tracking_bits(dict(bypass, bypass_resync="held_mask")), 620)
        self.assertEqual(cm.tracking_bits(dict(DEFAULT, mode="dual", bypass_resync="held_mask")), 616)
        old = dict(bypass)
        del old["bypass_resync"]  # a saved result from before the resync ran without it
        self.assertEqual(cm.tracking_bits(old), 624)
        base = dict(DEFAULT, owner_bypass_entries=4, owner_bypass_ways=4)
        budget, resync = cm.budget_capacities(base, "dual_bypass_resync", 16)
        self.assertEqual((resync["mode"], resync["bypass_resync"], resync["directory_line_entries"],
                          resync["directory_region_entries"], resync["owner_bypass_entries"]), ("dual", "held_mask", 8, 8, 4))
        self.assertEqual(cm.tracking_bits(resync), 496)
        _, charged = cm.budget_capacities(base, "dual_bypass_resync_charged", 16)
        self.assertEqual((charged["bypass_resync"], charged["directory_line_entries"],
                          charged["directory_region_entries"]), ("held_mask", 4, 4))
        self.assertLessEqual(cm.tracking_bits(charged) + cm.bypass_table_bits(charged), budget)
        # Every other mode runs with the probe filters off, whatever the base says.
        on = dict(base, bypass_resync="held_mask")
        for mode in cm.MODES + ("dual_bypass", "dual_bypass_charged", "region_buffer", "dual_merge", "region_fill"):
            _, config = cm.budget_capacities(on, mode, 16)
            self.assertEqual({k: config[k] for k in cm.PROBE_FILTERS_OFF}, cm.PROBE_FILTERS_OFF, mode)

    def test_split_storage_and_budgets(self):
        # docs/metrics.md, Probe filter storage: the recently-split filter's bits are tracking bits,
        # counted only where the filter is active. At budget 496 the uncharged split mode keeps
        # dual_bypass's tables (8 line, 7 region entries of 32 bits) and exceeds the budget by the
        # 64 filter bits; the charged twin's tables share 496 - 200 - 64 = 232: 3 line entries of
        # 31 bits and 3 region entries of 32, 116 bits each. With the resync, a region
        # entry is 31 bits, and the uncharged form has 8 of each.
        bypass = dict(DEFAULT, mode="dual", owner_bypass_entries=16, owner_bypass_ways=16)
        self.assertEqual(cm.tracking_bits(dict(bypass, split_filter_bits=128)), 624 + 128)
        self.assertEqual(cm.tracking_bits(dict(DEFAULT, mode="dual", split_filter_bits=128)), 616)
        self.assertEqual(cm.tracking_bits(dict(DEFAULT, mode="line", split_filter_bits=128)), 496)
        old = dict(bypass)
        del old["split_filter_bits"]
        self.assertEqual(cm.tracking_bits(old), 624)
        base = dict(DEFAULT, owner_bypass_entries=4, owner_bypass_ways=4, split_filter_bits=64, split_filter_period=32)
        expected = {"dual_bypass_split": ("none", 8, 7, 8 * 31 + 7 * 32 + 64),
                    "dual_bypass_split_charged": ("none", 3, 3, 3 * 31 + 3 * 32 + 64),
                    "dual_bypass_resync_split": ("held_mask", 8, 8, 8 * 31 + 8 * 31 + 64),
                    "dual_bypass_resync_split_charged": ("held_mask", 3, 3, 3 * 31 + 3 * 31 + 64)}
        for mode, (resync, line, region, bits) in expected.items():
            budget, config = cm.budget_capacities(base, mode, 16)
            self.assertEqual((config["mode"], config["bypass_resync"], config["split_filter_bits"],
                              config["split_filter_period"], config["directory_line_entries"],
                              config["directory_region_entries"], cm.tracking_bits(config)),
                             ("dual", resync, 64, 32, line, region, bits), mode)
            if mode.endswith("_charged"):
                self.assertLessEqual(cm.tracking_bits(config) + cm.bypass_table_bits(config), budget)
        # Every other mode runs with the filter off, whatever the base says.
        for mode in cm.MODES + ("dual_bypass", "dual_bypass_resync_charged", "region_buffer", "dual_merge"):
            _, config = cm.budget_capacities(base, mode, 16)
            self.assertEqual({k: config[k] for k in cm.PROBE_FILTERS_OFF},
                             dict(cm.PROBE_FILTERS_OFF, bypass_resync=config["bypass_resync"]), mode)
        with self.assertRaises(ValueError):
            cm.budget_capacities(dict(base, split_filter_bits=0), "dual_bypass_split", 16)  # no filter named

    def test_bloom_storage_and_budgets(self):
        # docs/metrics.md, Probe filter storage: A * bypass_filter_bits are tracking bits, counted only
        # with the owner bypass. At budget 496 the uncharged bloom16 keeps dual_bypass's tables (8 line,
        # 7 region entries) and exceeds the budget by 2 * 16 bits; the charged twin's tables share
        # 496 - 200 - 32 = 264: 4 line entries of 31 bits and 4 region entries of 32.
        bypass = dict(DEFAULT, mode="dual", owner_bypass_entries=16, owner_bypass_ways=16)
        self.assertEqual(cm.tracking_bits(dict(bypass, bypass_filter_bits=16)), 624 + 32)
        self.assertEqual(cm.tracking_bits(dict(DEFAULT, mode="dual", bypass_filter_bits=16)), 616)
        base = dict(DEFAULT, owner_bypass_entries=4, owner_bypass_ways=4)
        for mode, (line, region) in {"dual_bypass_bloom16": (8, 7), "dual_bypass_bloom16_charged": (4, 4)}.items():
            budget, config = cm.budget_capacities(base, mode, 16)
            self.assertEqual((config["mode"], config["bypass_filter_bits"], config["directory_line_entries"],
                              config["directory_region_entries"], cm.tracking_bits(config)),
                             ("dual", 16, line, region, line * 31 + region * 32 + 32), mode)
        self.assertLessEqual(cm.tracking_bits(config) + cm.bypass_table_bits(config), budget)
        self.assertEqual([cm.bloom_bits(m) for m in ("dual_bypass_bloom8", "dual_bypass_bloom8_charged",
                                                     "dual_bypass_bloom12", "dual_bypass_bloom08",
                                                     "dual_bypass_bloom", "dual_bypass")], [8, 8, None, None, None, None])
        # Decision 0012's sizing arithmetic for the largest charged bloom modes: workloads-v2-bypass
        # x0.5 (B = 1,728, tables 736 bits) leaves 368 bits per table, 3 line and 2 region sets of 4
        # ways; headline x0.25 (B = 204,800, 16 tags of 4 ways: 1,680 bits) leaves 19,640, 42 line
        # and 30 region sets of 16 ways.
        for path, factor, m, budget_bits, tables, sets in (
                ("configs/workloads/workloads-small-plru.yml", 0.5, 128, 1728, 736, (3, 2)),
                ("configs/workloads/workloads-headline.yml", 0.25, 32768, 204800, 1680, (42, 30))):
            base = dict(cm.read_flat_config(ROOT / path), owner_bypass_entries=16, owner_bypass_ways=4)
            budget, config = cm.budget_capacities(base, f"dual_bypass_bloom{m}_charged",
                                                  cm.budget_line_entries(base, factor))
            self.assertEqual((budget, cm.bypass_table_bits(config), cm.filter_bits(config)),
                             (budget_bits, tables, base["agent_count"] * m))
            self.assertEqual((config["directory_line_entries"] // config["directory_line_ways"],
                              config["directory_region_entries"] // config["directory_region_ways"]), sets)
        with self.assertRaises(ValueError):  # 200 table bits and 512 filter bits leave nothing of 496
            cm.budget_capacities(dict(base, split_filter_bits=512), "dual_bypass_split_charged", 16)

    def test_hidden_storage_and_budgets(self):
        # docs/metrics.md, Non-inclusive filter storage: F = 64 * 4 = 256 makes line mode's 496
        # bits 752 and dual's 616 872; region and software mode leave the filter inactive, and a
        # saved result without the fields ran without it.
        hidden = dict(DEFAULT, hidden_filter_buckets=64, hidden_filter_counter_bits=4)
        self.assertEqual([cm.tracking_bits(dict(hidden, mode=m)) for m in cm.MODES + ("software",)],
                         [752, 116, 872, 0])
        self.assertEqual(cm.hidden_filter_bits(dict(hidden, mode="dual", dual_pool_entries=4, dual_pool_ways=2)), 256)
        old = dict(DEFAULT)
        del old["hidden_filter_buckets"], old["hidden_filter_counter_bits"]
        self.assertEqual(cm.tracking_bits(old), 496)
        # At budget 496 with F = 4 * 2 = 8, line_hidden's fully associative table gets
        # (496 - 8) // 31 = 15 entries; dual_hidden's tables share 488, 244 each: 7 line
        # entries of 31 bits and 8 region entries of 30.
        base = dict(DEFAULT, hidden_filter_buckets=4, hidden_filter_counter_bits=2)
        expected = {"line_hidden": ("line", 15, 15 * 31 + 8), "dual_hidden": ("dual", 7, 7 * 31 + 8 * 30 + 8)}
        for mode, (config_mode, line, bits) in expected.items():
            budget, config = cm.budget_capacities(base, mode, 16)
            self.assertEqual((budget, config["mode"], config["hidden_filter_buckets"],
                              config["hidden_filter_counter_bits"], config["directory_line_entries"],
                              config["directory_line_ways"], cm.tracking_bits(config)),
                             (496, config_mode, 4, 2, line, line, bits), mode)
        self.assertEqual(cm.budget_capacities(base, "dual_hidden", 16)[1]["directory_region_entries"], 8)
        # 64 * 4 = 256 bits leave 240: 7 line entries, or two halves of 120: 3 and 4.
        _, config = cm.budget_capacities(hidden, "line_hidden", 16)
        self.assertEqual(config["directory_line_entries"], 7)
        _, config = cm.budget_capacities(hidden, "dual_hidden", 16)
        self.assertEqual((config["directory_line_entries"], config["directory_region_entries"]), (3, 4))
        # Every other mode runs with the filter off, whatever the base says.
        for mode in cm.MODES + ("dual_merge", "dual_pool", "region_fill", "region_sectored"):
            _, config = cm.budget_capacities(base, mode, 16)
            self.assertEqual({k: config[k] for k in cm.HIDDEN_FILTER_OFF}, cm.HIDDEN_FILTER_OFF, mode)
        with self.assertRaisesRegex(ValueError, "needs hidden_filter_buckets"):
            cm.budget_capacities(DEFAULT, "line_hidden", 16)
        with self.assertRaisesRegex(ValueError, "needs clean_eviction: notify"):
            cm.budget_capacities(dict(base, clean_eviction="silent"), "dual_hidden", 16)
        with self.assertRaises(ValueError):  # 512 filter bits leave nothing of 496
            cm.budget_capacities(dict(base, hidden_filter_buckets=256), "line_hidden", 16)

    def test_sectored_storage(self):
        # docs/metrics.md, Sectored region storage: 1 + 24 + 4 * (2 + 1) = 37 bits per one-set entry,
        # 4 * 37 = 148 for region-default against 116 coarse; outside region mode the field is inactive.
        sectored = dict(DEFAULT, mode="region", region_entry="sectored")
        self.assertEqual(cm.tracking_bits(sectored), 148)
        self.assertEqual(cm.tracking_bits(dict(sectored, region_entry="coarse")), 116)
        self.assertEqual(cm.tracking_bits(dict(sectored, mode="dual")), 616)
        # The headline sizes, A = 5 and R = 16, one set: tag 32 - log2(64 * 16) = 22, so 1 + 22 + 16 * 6 = 119.
        headline = cm.read_flat_config(ROOT / "configs/workloads/workloads-headline.yml")
        one_set = dict(headline, mode="region", region_entry="sectored", directory_region_entries=1,
                       directory_region_ways=1)
        self.assertEqual(cm.tracking_bits(one_set), 119)

    def test_pool_storage(self):
        # docs/metrics.md, Dual variant storage, one-set slots: 2 + max(26 + 2 + 2, 24 + 1 + 4) = 32 at
        # A = 2, R = 4, and 2 + max(26 + 2 + 5, 22 + 3 + 16) = 43 at the headline sizes. Merge adds no bits.
        pool = dict(DEFAULT, mode="dual", dual_pool_entries=8, dual_pool_ways=8)
        self.assertEqual(cm.tracking_bits(pool), 8 * 32)
        self.assertEqual(cm.tracking_bits(dict(DEFAULT, mode="dual", dual_merge="lazy")), 616)
        headline = cm.read_flat_config(ROOT / "configs/workloads/workloads-headline.yml")
        self.assertEqual(cm.pool_slot_bits(dict(headline, mode="dual"), 1), 43)
        # With the bypass g = 2 widens the region body: 2 + max(30, 24 + 1 + 4 + 2) = 33
        # (workloads/tests/README.md, Pool and the owner bypass).
        self.assertEqual(cm.tracking_bits(dict(pool, dual_pool_entries=4, dual_pool_ways=4, owner_bypass_entries=4,
                                               owner_bypass_ways=4)), 132)
        # Four sets of two drop two bits of each tag: 2 + max(24 + 2 + 2, 22 + 1 + 4) = 30.
        self.assertEqual(cm.tracking_bits(dict(pool, dual_pool_ways=2)), 240)
        # One CACTI array: tag T'_L and the rest of the slot.
        self.assertEqual([(t["name"], t["entries"], t["ways"], t["tag_bits"], t["other_bits"])
                          for t in cm.directory_tables(dict(pool, dual_pool_ways=2))], [("pool", 8, 2, 24, 6)])
        # The pool is inactive outside dual mode.
        self.assertEqual(cm.tracking_bits(dict(pool, mode="line")), 496)
        with self.assertRaises(ValueError):
            cm.tracking_bits(dict(pool, dual_pool_ways=1))

    def test_pool_and_share_sizes_table(self):
        # docs/metrics.md, Dual variant storage: the workloads-v2 budgets and the headline x1.
        base = cm.read_flat_config(ROOT / "configs/workloads/workloads-small-plru.yml")
        for factor, budget, line, dual, pool, slot, share25, share75 in (
                (2, 6400, 256, (116, 128), 236, 27, (56, 192), (184, 56)),
                (1, 3328, 128, (56, 64), 116, 28, (28, 96), (92, 28)),
                (0.5, 1728, 64, (28, 32), 56, 29, (12, 48), (44, 12)),
                (0.25, 896, 32, (12, 16), 28, 30, (4, 24), (20, 4))):
            with self.subTest(factor):
                entries = cm.budget_line_entries(base, factor)
                self.assertEqual(entries, line)
                sizes = {}
                for mode in ("dual", "dual_pool", "dual_pool_merge", "dual_line25", "dual_line50", "dual_line75"):
                    bits, config = cm.budget_capacities(base, mode, entries)
                    self.assertEqual(bits, budget)
                    self.assertLessEqual(cm.tracking_bits(config), budget)
                    sizes[mode] = config
                for mode in ("dual_pool", "dual_pool_merge"):
                    config = sizes[mode]
                    self.assertEqual((config["dual_pool_entries"], config["dual_pool_ways"]), (pool, 4))
                    self.assertEqual(cm.pool_slot_bits(config, pool // 4), slot)
                for mode, want in (("dual", dual), ("dual_line25", share25), ("dual_line50", dual),
                                   ("dual_line75", share75)):
                    config = sizes[mode]
                    self.assertEqual((config["directory_line_entries"], config["directory_region_entries"]), want, mode)
                # dual_line50 selects exactly dual's tables.
                self.assertEqual(sizes["dual_line50"], sizes["dual"])
        # At x0.125 a 25% share leaves no 4-way line set and a 75% share no region set.
        entries = cm.budget_line_entries(base, 0.125)
        for mode in ("dual_line25", "dual_line75"):
            with self.assertRaises(ValueError):
                cm.budget_capacities(base, mode, entries)
        headline = cm.read_flat_config(ROOT / "configs/workloads/workloads-headline.yml")
        bits, config = cm.budget_capacities(headline, "dual_pool", cm.budget_line_entries(headline, 1))
        self.assertEqual((bits, config["dual_pool_entries"], cm.pool_slot_bits(config, config["dual_pool_entries"]
                                                                                // config["dual_pool_ways"])),
                         (753664, 22832, 33))
        # A budget that leaves no set of the pool stops the experiment.
        with self.assertRaises(ValueError):
            cm.largest_pool(dict(base, mode="dual"), 4, 100)

    def test_pool_and_share_edges(self):
        # docs/metrics.md, Dual variant storage, on default.yml (A = 2, R = 4).
        dual = dict(DEFAULT, mode="dual")
        # Two sets of four 31-bit slots fill 248 bits exactly, and fit.
        self.assertEqual(cm.largest_pool(dual, 4, 248), (8, 4))
        # A fully associative pool needs two 32-bit slots; a pool needs two ways.
        self.assertEqual(cm.largest_pool(dual, None, 64), (2, 2))
        with self.assertRaisesRegex(ValueError, "two slots"):
            cm.largest_pool(dual, None, 63)
        with self.assertRaisesRegex(ValueError, "at least 2 ways"):
            cm.largest_pool(dual, 1, 10000)
        # The pool takes the base line table's ways, not the region table's. L = 16 in four
        # 4-way sets: B = 16 * 29 = 464. Four pool sets of 30-bit slots need 480; three sets
        # keep one index bit, so 31-bit slots: 12 slots, 372 bits.
        base = dict(DEFAULT, directory_line_ways=4, directory_region_ways=2)
        bits, config = cm.budget_capacities(base, "dual_pool", 16)
        self.assertEqual((bits, config["dual_pool_entries"], config["dual_pool_ways"]), (464, 12, 4))
        # dual_line25 at L = 9: B = 279. The line table is the largest within
        # floor(25 * 279 / 100) = 69 bits, two 31-bit entries; the region table the largest
        # within floor(75 * 279 / 100) = 209, six 30-bit entries (B - 69 = 210 would fit seven).
        bits, config = cm.budget_capacities(DEFAULT, "dual_line25", 9)
        self.assertEqual((bits, config["directory_line_entries"], config["directory_region_entries"]), (279, 2, 6))

    def test_sectored_entry_size_on_each_config(self):
        # workloads/tests/README.md, Sectored region, "Entry size on each config": stored tag,
        # entry bits, sectored total, lines covered and coarse total.
        for names, tag, entry, total, covered, coarse in (
                (("default", "permission", "exclusive", "forward", "silent"), 24, 37, 148, 16, 116),
                (("evict",), 24, 37, 74, 8, 58), (("one-entry",), 24, 37, 37, 4, 29),
                (("a4",), 24, 45, 180, 16, 124), (("sets-rr", "sets-plru"), 23, 36, 144, 16, 112)):
            for name in names:
                with self.subTest(name):
                    config = cm.read_flat_config(ROOT / f"configs/region/region-{name}.yml")
                    sectored = dict(config, region_entry="sectored")
                    table = cm.directory_tables(sectored)[0]
                    self.assertEqual((table["tag_bits"], table["tag_bits"] + table["other_bits"],
                                      cm.tracking_bits(sectored), table["entries"] * config["region_lines"],
                                      cm.tracking_bits(config)), (tag, entry, total, covered, coarse))

    def test_sectored_sizes_table(self):
        # docs/metrics.md, Sectored region storage: line L, coarse region E, and sectored E with its
        # entry bits at each listed budget, by the selection rule.
        plru = cm.read_flat_config(ROOT / "configs/workloads/workloads-small-plru.yml")
        a4 = cm.read_flat_config(ROOT / "configs/line/line-sets-a4.yml")
        headline = cm.read_flat_config(ROOT / "configs/workloads/workloads-headline.yml")
        for base, factor, bits, line, region, entries, entry_bits in (
                (plru, 1, 3328, 128, 136, 100, 33), (plru, 0.125, 464, 16, 16, 12, 36),
                (a4, 1, 1440, 48, 48, 32, 42), (headline, 1, 753664, 32768, 39664, 6784, 111)):
            with self.subTest(base=base["agent_count"], factor=factor):
                line_entries = cm.budget_line_entries(base, factor)
                budget, line_config = cm.budget_capacities(base, "line", line_entries)
                _, coarse = cm.budget_capacities(base, "region", line_entries)
                _, config = cm.budget_capacities(base, "region_sectored", line_entries)
                table = cm.directory_tables(config)[0]
                self.assertEqual((budget, line_config["directory_line_entries"], coarse["directory_region_entries"],
                                  config["directory_region_entries"], table["tag_bits"] + table["other_bits"]),
                                 (bits, line, region, entries, entry_bits))
                self.assertEqual((config["mode"], config["region_entry"], coarse["region_entry"]),
                                 ("region", "sectored", "coarse"))
                self.assertLessEqual(cm.tracking_bits(config), budget)

    def test_inactive_table_costs_nothing(self):
        for field, mode in (("directory_region_entries", "line"), ("directory_line_entries", "region")):
            for entries in (1, 9, 1000):
                with self.subTest(field=field, entries=entries):
                    self.assertEqual(cm.tracking_bits(dict(
                        DEFAULT, mode=mode, **{field: entries, field.replace("entries", "ways"): entries})),
                        cm.tracking_bits(dict(DEFAULT, mode=mode)))

    def test_no_replacement_bits(self):
        # One entry costs its entry bits only: no round-robin pointer.
        one = dict(DEFAULT, mode="line", directory_line_entries=1, directory_line_ways=1)
        self.assertEqual(cm.tracking_bits(one), 31)
        for entries in (2, 8, 129):
            config = dict(DEFAULT, mode="line", directory_line_entries=entries, directory_line_ways=entries)
            self.assertEqual(cm.tracking_bits(config), 31 * entries)

    def test_sets_shorten_the_tag(self):
        # 16 entries, 4 ways: 4 sets, tag 26 - 2 = 24, so 16 * (1 + 24 + 2 + 2) = 464.
        config = dict(DEFAULT, mode="line", directory_line_ways=4)
        self.assertEqual(cm.tracking_bits(config), 464)
        # Region mode, 4 entries in 2 ways: 2 sets, tag 24 - 1 = 23, so 4 * (1 + 23 + 2 + 2) = 112.
        self.assertEqual(cm.tracking_bits(dict(DEFAULT, mode="region", directory_region_ways=2)), 112)
        # Three sets use floor(log2 3) = 1 index bit.
        self.assertEqual(cm.stored_tag_bits(26, 3), 25)
        self.assertEqual(cm.stored_tag_bits(26, 4), 24)

    def test_pointer_bits_still_used_for_owner(self):
        self.assertEqual([cm.pointer_bits(n) for n in (1, 2, 3, 128, 129)], [0, 1, 2, 7, 8])

    def test_software_has_no_tracking_bits(self):
        self.assertEqual(cm.tracking_bits(dict(DEFAULT, mode="software")), 0)
        with self.assertRaises(ValueError):
            cm.directory_tables(dict(DEFAULT, mode="software"))

    def test_bad_tables(self):
        with self.assertRaises(ValueError):
            cm.tracking_bits(dict(DEFAULT, mode="line", directory_line_ways=5))
        with self.assertRaises(ValueError):
            cm.stored_tag_bits(3, 16)


class BudgetTest(unittest.TestCase):
    def capacities(self, base, mode, line_entries):
        budget, config = cm.budget_capacities(base, mode, line_entries)
        return budget, config["directory_line_entries"], config["directory_region_entries"], config

    def test_plan_example(self):
        # Fully associative base, workloads-small, L = 128. By hand: budget 128 * 31 = 3968;
        # region slot 29 bits gives 136 entries (3944); dual halves are 1984, so
        # 1984 / 31 = 64 line entries and 1984 / 30 = 66 region entries (1980).
        for mode, bits, line, region in (("line", 3968, 128, 32), ("region", 3944, 128, 136),
                                         ("dual", 3964, 64, 66)):
            with self.subTest(mode=mode):
                budget, l, e, config = self.capacities(SMALL, mode, 128)
                self.assertEqual((budget, cm.tracking_bits(config)), (3968, bits))
                # Inactive fields keep the base value.
                self.assertEqual((l, e), (line if mode != "region" else SMALL["directory_line_entries"],
                                          region if mode != "line" else SMALL["directory_region_entries"]))
                for table in cm.directory_tables(config):  # fully associative: one set
                    self.assertEqual(table["sets"], 1)

    def test_set_associative_by_hand(self):
        # Line 4 ways, region 2 ways, L = 16 (4 sets, tag 24): budget 16 * 29 = 464.
        base = dict(DEFAULT, directory_line_ways=4, directory_region_ways=2)
        # Region mode: bits(S) = 2S * (29 - floor(log2 S)); S = 8 costs 416, S = 9 costs 468.
        budget, config = cm.budget_capacities(base, "region", 16)
        self.assertEqual((budget, config["directory_region_entries"], config["directory_region_ways"],
                          cm.tracking_bits(config)), (464, 16, 2, 416))
        # Dual halves are 232: line 4 ways, S = 1 costs 124 and S = 2 costs 240;
        # region slot 1 + 1 + 4 = 6 + 24 tag, 2 ways, S = 4 costs 8 * 28 = 224 and S = 5 costs 280.
        _, config = cm.budget_capacities(base, "dual", 16)
        self.assertEqual((config["directory_line_entries"], config["directory_line_ways"],
                          config["directory_region_entries"], config["directory_region_ways"]),
                         (4, 4, 8, 2))
        self.assertEqual(cm.tracking_bits(config), 124 + 224)
        _, config = cm.budget_capacities(base, "line", 16)
        self.assertEqual((config["directory_line_entries"], cm.tracking_bits(config)), (16, 464))
        with self.assertRaises(ValueError):
            cm.budget_capacities(base, "line", 18)

    def test_largest_whole_sets_across_a_power_of_two(self):
        # One way, unit tag 26, 5 other bits: S = 31 costs 31 * 27 = 837 but S = 32 costs
        # 32 * 26 = 832, so a budget of 835 selects 32 sets, which bisection would miss.
        self.assertEqual(cm.largest_table(26, 5, 1, 835), (32, 1))
        self.assertEqual(cm.largest_table(26, 5, 1, 836), (32, 1))
        self.assertEqual(cm.largest_table(26, 5, 1, 831), (30, 1))  # 30 * 27 = 810; 31 * 27 = 837
        self.assertEqual(cm.largest_table(26, 5, None, 835), (26, 26))  # 835 // 31

    def test_chosen_capacity_is_largest_that_fits(self):
        bases = (DEFAULT, SMALL, dict(SMALL, directory_line_ways=8, directory_region_ways=4))
        for base in bases:
            for line_entries in (base["cpu_cache_lines"], 2 * base["cpu_cache_lines"]):
                for mode in ("region", "dual"):
                    budget, _, _, config = self.capacities(base, mode, line_entries)
                    limit = budget // 2 if mode == "dual" else budget
                    for table in cm.directory_tables(config):
                        cost = table["entries"] * (table["tag_bits"] + table["other_bits"])
                        with self.subTest(base=base["directory_line_ways"], line_entries=line_entries,
                                          mode=mode, table=table["name"]):
                            self.assertLessEqual(cost, limit)
                            # Every larger whole-set count overshoots, within one set of the budget.
                            for more in range(1, 40):
                                larger = dict(config, **{
                                    f"directory_{table['name']}_entries": table["entries"] + more * table["ways"]})
                                if base[f"directory_{table['name']}_ways"] == base[f"directory_{table['name']}_entries"]:
                                    larger[f"directory_{table['name']}_ways"] = table["entries"] + more
                                    larger[f"directory_{table['name']}_entries"] = table["entries"] + more
                                bigger = [t for t in cm.directory_tables(larger) if t["name"] == table["name"]][0]
                                self.assertGreater(bigger["entries"] * (bigger["tag_bits"] + bigger["other_bits"]),
                                                   limit)
                    self.assertLessEqual(cm.tracking_bits(config), budget)

    def test_budget_too_small(self):
        with self.assertRaises(ValueError):
            cm.largest_table(26, 6, None, 10)
        with self.assertRaises(ValueError):
            cm.largest_table(26, 6, 4, 100)


class BudgetRuleTest(unittest.TestCase):
    """L = factor * all agents' cached lines, rounded down to whole line-table sets."""

    def test_two_equal_agents_keep_the_old_capacities(self):
        # The old rule was L = old factor * cpu_cache_lines with factors 2 and 1; the new
        # factors 1 and 0.5 give the same L, and so the same budget and E.
        for base, old_full in ((SMALL, 128), (DEFAULT, 16)):
            self.assertEqual(cm.budget_line_entries(base, 1), old_full)
            self.assertEqual(cm.budget_line_entries(base, 0.5), old_full // 2)
        # test_plan_example's capacities at L = 128.
        for mode, line, region in (("region", None, 136), ("dual", 64, 66)):
            _, config = cm.budget_capacities(SMALL, mode, cm.budget_line_entries(SMALL, 1))
            if line:
                self.assertEqual(config["directory_line_entries"], line)
            self.assertEqual(config["directory_region_entries"], region)

    def five_agents(self, **override):
        # 4 CPUs with 8-line caches and 1 accelerator with 32: 4 * 8 + 32 = 64 cached lines.
        return dict(DEFAULT, agent_count=5, cpu_agents=4, cpu_cache_lines=8, accel_cache_lines=32,
                    **override)

    def test_five_unequal_agents_fully_associative_by_hand(self):
        base = self.five_agents()
        self.assertEqual(cm.cached_lines(base), 64)
        # Factor 1: L = 64. A line slot is 1 + 26 + 2 + 5 = 34 bits, so the budget is 2176.
        # Region slot 1 + 24 + 2 + 5 = 32: 2176 / 32 = 68 entries. Dual halves of 1088:
        # 1088 / 34 = 32 line entries; dual region slot 1 + 24 + p(5) = 3 + 4 = 32, so 34.
        line_entries = cm.budget_line_entries(base, 1)
        self.assertEqual(line_entries, 64)
        expected = {"line": (2176, 64, None), "region": (2176, None, 68), "dual": (2176, 32, 34)}
        for mode, (bits, line, region) in expected.items():
            with self.subTest(mode=mode):
                budget, config = cm.budget_capacities(base, mode, line_entries)
                self.assertEqual(budget, bits)
                if line:
                    self.assertEqual(config["directory_line_entries"], line)
                if region:
                    self.assertEqual(config["directory_region_entries"], region)
                self.assertEqual(cm.tracking_bits(config), 2176)

    def test_five_unequal_agents_set_associative_by_hand(self):
        # 16 and 8 entries in 4 ways: both tables set-associative, so they keep 4 ways.
        base = self.five_agents(directory_line_ways=4, directory_region_entries=8,
                                directory_region_ways=4)
        # Factor 0.25: L = 16 in 4 sets, tag 26 - 2 = 24, slot 1 + 24 + 2 + 5 = 32: budget 512.
        line_entries = cm.budget_line_entries(base, 0.25)
        self.assertEqual(line_entries, 16)
        # Region, 4 ways: bits(S) = 4S * (32 - floor(log2 S)); S = 4 costs 480, S = 5 costs 600.
        budget, config = cm.budget_capacities(base, "region", line_entries)
        self.assertEqual((budget, config["directory_region_entries"], cm.tracking_bits(config)),
                         (512, 16, 480))
        # Dual halves of 256. Line: S = 1 costs 4 * 34 = 136, S = 2 costs 8 * 33 = 264.
        # Region slot 1 + 24 - floor(log2 S) + 3 + 4: S = 2 costs 8 * 31 = 248, S = 3 costs 372.
        _, config = cm.budget_capacities(base, "dual", line_entries)
        self.assertEqual((config["directory_line_entries"], config["directory_region_entries"],
                          cm.tracking_bits(config)), (4, 8, 136 + 248))

    def test_fractional_factors_round_down_to_whole_sets(self):
        self.assertEqual([cm.budget_line_entries(SMALL, f) for f in (2, 0.25, 0.125, 0.3)],
                         [256, 32, 16, 38])  # 0.3 * 128 = 38.4
        four_way = dict(SMALL, directory_line_ways=4)
        self.assertEqual(cm.budget_line_entries(four_way, 0.3), 36)  # 9.6 sets of 4
        # Exact decimal arithmetic: in floating point 0.29 * 100 is 28.999999999999996.
        hundred = dict(DEFAULT, cpu_cache_lines=50, accel_cache_lines=50, cache_ways=50)
        self.assertEqual(cm.budget_line_entries(hundred, 0.29), 29)

    def test_budget_too_small(self):
        with self.assertRaises(ValueError):
            cm.budget_line_entries(DEFAULT, 0.05)  # 0.8 line entries
        with self.assertRaises(ValueError):
            cm.budget_line_entries(dict(DEFAULT, directory_line_ways=4), 0.2)  # 3.2: under one set
        # Four agents, 48 cached lines, 4-way tables: at 0.125, L = 4 (one set) costs 132 bits,
        # and dual's half, 66, holds no 4-way set. The whole experiment stops.
        base = cm.read_flat_config(ROOT / "configs/line/line-sets-a4.yml")
        experiment = ExpansionTest.experiment(self, budgets={"tiny": 0.125})
        with self.assertRaisesRegex(ValueError, "budget tiny in dual mode"):
            cm.expand(experiment, base)


class ExpansionTest(unittest.TestCase):
    def experiment(self, **override):
        return {"workloads": ["handoff-tiny", "gemm-tiny"], "seeds": [1, 2], "modes": list(cm.MODES),
                "read_grants": ["exclusive", "shared"], "budgets": {"full": 1, "half": 0.5},
                "full_check_every": 1000, "base_config": "configs/default.yml"} | override

    def test_run_count_order_and_fields(self):
        runs = cm.expand(self.experiment(), DEFAULT)
        self.assertEqual(len(runs), 2 * 2 * 2 * 2 * 3)
        self.assertEqual(len({r["run_id"] for r in runs}), len(runs))
        self.assertEqual([r["mode"] for r in runs[:3]], ["line", "region", "dual"])
        for run in runs:
            self.assertEqual(list(run["config"]), list(cm.CONFIG_FIELDS))
            self.assertEqual(run["config"]["seed"], run["seed"])
            self.assertEqual(run["config"]["read_grant"], run["read_grant"])
            self.assertLessEqual(cm.tracking_bits(run["config"]), run["budget_bits"])
            for field in ("memory_bytes", "line_bytes", "region_lines", "cpu_cache_lines"):
                self.assertEqual(run["config"][field], DEFAULT[field])
            # Tables stay fully associative, so the C++ parser accepts every config.
            self.assertEqual(run["config"]["directory_line_ways"], run["config"]["directory_line_entries"])
            self.assertEqual(run["config"]["directory_region_ways"],
                             run["config"]["directory_region_entries"])

    def test_one_broadcast_run_per_workload_seed_and_grant(self):
        # Broadcast needs no handoffs, so random-tiny gets its runs too; with sectored entries
        # in the base, broadcast still runs with every directory option off.
        base = dict(DEFAULT, region_entry="sectored", owner_bypass_entries=4, owner_bypass_ways=4)
        runs = cm.expand(self.experiment(workloads=["random-tiny"], modes=["line", "broadcast", "software"]), base)
        broadcast = [r for r in runs if r["mode"] == "broadcast"]
        # 2 seeds x (2 budgets x 2 grants x line + 2 broadcast runs); no software trace.
        self.assertEqual((len(runs), len(broadcast)), (2 * 6, 4))
        self.assertEqual([r["mode"] for r in runs[:6]], ["line"] * 4 + ["broadcast"] * 2)
        for run in broadcast:
            self.assertEqual(run["run_id"], f"random-tiny.s{run['seed']}.{run['read_grant']}.broadcast")
            self.assertEqual((run["budget"], run["budget_factor"], run["budget_bits"]), ("", "", 0))
            self.assertEqual(run["config"], dict(DEFAULT, mode="broadcast", read_grant=run["read_grant"],
                                                 seed=run["seed"]))
            self.assertEqual(cm.tracking_bits(run["config"]), 0)
            self.assertIn("broadcast mode, no directory", cm.flat_config_text(run))
        sized = cm.expand(self.experiment(modes=["broadcast"], region_sizes=[4, 8]), DEFAULT)
        self.assertEqual({r["region_lines"] for r in sized}, {""})
        self.assertEqual(len(sized), 2 * 2 * 2)

    def test_budgets_follow_line_mode(self):
        by_budget = {(r["budget"], r["mode"]): r for r in cm.expand(self.experiment(), DEFAULT)}
        self.assertEqual(by_budget["full", "line"]["config"]["directory_line_entries"], 16)
        self.assertEqual(by_budget["half", "line"]["config"]["directory_line_entries"], 8)
        self.assertEqual(by_budget["full", "line"]["budget_bits"], 496)
        for budget in ("full", "half"):
            self.assertEqual(by_budget[budget, "region"]["budget_bits"],
                             by_budget[budget, "line"]["budget_bits"])
            self.assertEqual(cm.tracking_bits(by_budget[budget, "line"]["config"]),
                             by_budget[budget, "line"]["budget_bits"])

    def test_bypass_modes_expand_to_dual_configs(self):
        experiment = self.experiment(modes=["dual", "dual_bypass", "dual_bypass_charged"],
                                     owner_bypass_entries=1, owner_bypass_ways=1)
        runs = cm.expand(experiment, DEFAULT)
        self.assertEqual([r["mode"] for r in runs[:3]], ["dual", "dual_bypass", "dual_bypass_charged"])
        for run in runs:
            self.assertEqual(run["config"]["mode"], "dual")
            self.assertEqual(run["config"]["owner_bypass_entries"], 0 if run["mode"] == "dual" else 1)
            self.assertEqual(run["budget_bits"], 496 if run["budget"] == "full" else 248)
        # The runs' mode, not their configuration's, labels the rows.
        outcome = fake_outcome("dual", 1, 100)
        outcome["run"]["mode"] = "dual_bypass"
        outcome["result"]["configuration"] = runs[1]["config"]
        row = cm.raw_row(outcome)
        self.assertEqual((row["mode"], row["E"], row["tracking_bits"], row["bypass_table_bits"]),
                         ("dual_bypass", 7, 8 * 31 + 7 * 32, 50))
        with self.assertRaises(ValueError):  # Four tags per agent leave the charged half budget 24 bits.
            cm.expand(dict(experiment, owner_bypass_entries=4, owner_bypass_ways=4), DEFAULT)

    def test_resync_modes_expand_to_dual_configs(self):
        modes = ["dual", "dual_bypass", "dual_bypass_resync", "dual_bypass_resync_charged"]
        experiment = self.experiment(modes=modes, owner_bypass_entries=1, owner_bypass_ways=1)
        runs = cm.expand(experiment, DEFAULT)
        self.assertEqual([r["mode"] for r in runs[:4]], modes)
        for run in runs:
            self.assertEqual(run["config"]["mode"], "dual")
            self.assertEqual(run["config"]["bypass_resync"], "held_mask" if "resync" in run["mode"] else "none")
            self.assertLessEqual(cm.tracking_bits(run["config"]), run["budget_bits"])
        # The summary's owner bypass table lists the resync modes beside dual mode.
        rows = []
        for run in runs[:4]:
            outcome = fake_outcome("dual", 1, 100)
            outcome["run"]["mode"] = run["mode"]
            outcome["result"]["configuration"] = run["config"]
            rows.append(cm.raw_row(outcome))
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        bypass_table = markdown[markdown.index("Owner bypass:"):]
        self.assertIn("dual_bypass_resync |", bypass_table)
        self.assertIn("dual_bypass_resync_charged |", bypass_table)

    def test_split_modes_expand_to_dual_configs(self):
        modes = ["dual", "dual_bypass", "dual_bypass_split", "dual_bypass_split_charged",
                 "dual_bypass_resync_split", "dual_bypass_resync_split_charged"]
        experiment = self.experiment(modes=modes, owner_bypass_entries=1, owner_bypass_ways=1,
                                     split_filter_bits=8, split_filter_period=16)
        runs = cm.expand(experiment, DEFAULT)
        self.assertEqual([r["mode"] for r in runs[:6]], modes)
        for run in runs:
            split = "split" in run["mode"]
            self.assertEqual((run["config"]["mode"], run["config"]["split_filter_bits"],
                              run["config"]["split_filter_period"]), ("dual",) + ((8, 16) if split else (0, 1)))
            self.assertEqual(run["config"]["bypass_resync"], "held_mask" if "resync" in run["mode"] else "none")
            if not split or run["mode"].endswith("_charged"):
                self.assertLessEqual(cm.tracking_bits(run["config"]) + (cm.bypass_table_bits(run["config"])
                                                                        if split else 0), run["budget_bits"])
        # The summary's owner bypass table lists the split modes beside dual mode, with filtered grants.
        rows = []
        for run in runs[:6]:
            outcome = fake_outcome("dual", 1, 100)
            outcome["run"]["mode"] = run["mode"]
            outcome["result"]["configuration"] = run["config"]
            rows.append(cm.raw_row(outcome))
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        bypass_table = markdown[markdown.index("Owner bypass:"):]
        self.assertIn("| filtered grants |", bypass_table)
        for mode in modes[2:]:
            self.assertIn(f"{mode} |", bypass_table)

    def test_bloom_modes_expand_to_dual_configs(self):
        # bypass_filter_sizes adds dual_bypass_bloom<m> and its twin per m, after the listed modes.
        experiment = self.experiment(modes=["dual", "dual_bypass"], owner_bypass_entries=1, owner_bypass_ways=1,
                                     bypass_filter_sizes=[8, 32], split_filter_bits=8, split_filter_period=16)
        runs = cm.expand(experiment, DEFAULT)
        modes = ["dual", "dual_bypass", "dual_bypass_bloom8", "dual_bypass_bloom8_charged",
                 "dual_bypass_bloom32", "dual_bypass_bloom32_charged"]
        self.assertEqual([r["mode"] for r in runs[:6]], modes)
        for run in runs:
            m = cm.bloom_bits(run["mode"]) or 0
            # The bloom modes are the bypassed-line filter alone: no resync, no recently-split filter.
            self.assertEqual((run["config"]["mode"], run["config"]["bypass_filter_bits"],
                              run["config"]["bypass_resync"], run["config"]["split_filter_bits"]),
                             ("dual", m, "none", 0))
            if run["mode"].endswith("_charged"):
                self.assertLessEqual(cm.tracking_bits(run["config"]) + cm.bypass_table_bits(run["config"]),
                                     run["budget_bits"])
        # The summary's owner bypass table lists the bloom modes beside dual mode, with skips,
        # messages and bytes.
        rows = []
        for run in runs[:6]:
            outcome = fake_outcome("dual", 1, 100)
            outcome["run"]["mode"] = run["mode"]
            outcome["result"]["configuration"] = run["config"]
            rows.append(cm.raw_row(outcome))
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        bypass_table = markdown[markdown.index("Owner bypass:"):]
        self.assertIn("| empty probes | messages | logical bytes | filter skips | filtered grants |", bypass_table)
        for mode in modes[2:]:
            self.assertIn(f"{mode} |", bypass_table)

    def test_region_buffer_modes_expand_to_region_configs(self):
        # One tag per agent: 2 * 26 = 52 table bits. Budget 496: 17 region entries of 29 bits, and
        # 15 charged (444 bits); budget 248: 8, and 6 charged (196 bits).
        experiment = self.experiment(modes=["region", "region_buffer", "region_buffer_charged"],
                                     owner_bypass_entries=1, owner_bypass_ways=1)
        runs = cm.expand(experiment, DEFAULT)
        self.assertEqual([r["mode"] for r in runs[:3]], ["region", "region_buffer", "region_buffer_charged"])
        by_budget = {(r["budget"], r["mode"]): r["config"] for r in runs}
        for run in runs:
            config = run["config"]
            self.assertEqual((config["mode"], config["region_entry"]), ("region", "coarse"))
            self.assertEqual(config["owner_bypass_entries"], 0 if run["mode"] == "region" else 1)
        for budget, plain, charged in (("full", 17, 15), ("half", 8, 6)):
            self.assertEqual([by_budget[budget, m]["directory_region_entries"] for m in experiment["modes"]],
                             [plain, plain, charged])
        outcome = fake_outcome("region", 1, 100)
        outcome["run"]["mode"] = "region_buffer_charged"
        outcome["result"]["configuration"] = by_budget["full", "region_buffer_charged"]
        row = cm.raw_row(outcome)
        self.assertEqual((row["mode"], row["L"], row["E"], row["tracking_bits"], row["bypass_table_bits"]),
                         ("region_buffer_charged", "", 15, 15 * 29, 52))
        rows = [cm.raw_row(fake_outcome("region", 1, 100)), row]
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        self.assertIn("Region buffer:", markdown)
        self.assertIn("| region_buffer_charged |", markdown.split("Region buffer:")[1])
        with self.assertRaises(ValueError):  # No table named.
            cm.expand(dict(experiment, owner_bypass_entries=0), DEFAULT)

    def test_sectored_mode_expands_to_region_configs(self):
        # Budget 496 at L = 16: 13 sectored entries of 37 bits (481); 248 at L = 8: 6 (222).
        runs = cm.expand(self.experiment(modes=["region", "region_sectored"]), DEFAULT)
        by_budget = {(r["budget"], r["mode"]): r for r in runs}
        for budget, entries in (("full", 13), ("half", 6)):
            config = by_budget[budget, "region_sectored"]["config"]
            self.assertEqual((config["mode"], config["region_entry"], config["directory_region_entries"]),
                             ("region", "sectored", entries))
            self.assertEqual(by_budget[budget, "region"]["config"]["region_entry"], "coarse")
        outcome = fake_outcome("region", 1, 100)
        outcome["run"]["mode"] = "region_sectored"
        outcome["result"]["configuration"] = by_budget["full", "region_sectored"]["config"]
        row = cm.raw_row(outcome)
        self.assertEqual((row["mode"], row["E"], row["lines_covered"], row["tracking_bits"]),
                         ("region_sectored", 13, 52, 481))
        self.assertEqual(cm.raw_row(fake_outcome("region", 1, 100))["lines_covered"], "")
        # The summary's L / E cell names the lines covered.
        rows = [row]
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        self.assertIn("| - / 13 (52 lines covered) |", markdown)

    def test_variant_modes_expand_to_dual_configs(self):
        # Budget 496 at L = 16 on default.yml (one-set tables): the pool takes all of it in
        # 32-bit slots, 15 slots; dual_merge has dual's tables; dual_line<p> comes after the
        # listed modes, and only the variant modes turn an option on.
        experiment = self.experiment(modes=["line", "dual", "dual_merge", "dual_pool", "dual_pool_merge"],
                                     dual_line_shares=[25, 50])
        runs = cm.expand(experiment, dict(DEFAULT, owner_bypass_entries=4, owner_bypass_ways=4))
        self.assertEqual([r["mode"] for r in runs[:7]],
                         ["line", "dual", "dual_merge", "dual_pool", "dual_pool_merge", "dual_line25", "dual_line50"])
        by_mode = {r["mode"]: r["config"] for r in runs[:7]}
        for mode, merge, pool in (("dual", "none", 0), ("dual_merge", "lazy", 0), ("dual_pool", "none", 15),
                                  ("dual_pool_merge", "lazy", 15), ("dual_line25", "none", 0),
                                  ("dual_line50", "none", 0)):
            config = by_mode[mode]
            self.assertEqual((config["mode"], config["dual_merge"], config["dual_pool_entries"],
                              config["owner_bypass_entries"]), ("dual", merge, pool, 0), mode)
        self.assertEqual(by_mode["dual_pool"]["dual_pool_ways"], 15)
        self.assertEqual(cm.tracking_bits(by_mode["dual_pool"]), 15 * 32)
        for mode in ("dual_merge", "dual_line50"):
            self.assertEqual({k: by_mode[mode][k] for k in ("directory_line_entries", "directory_region_entries")},
                             {k: by_mode["dual"][k] for k in ("directory_line_entries", "directory_region_entries")})
        # raw.csv names P for a pool and leaves L and E blank.
        outcome = fake_outcome("dual", 1, 100)
        outcome["run"]["mode"] = "dual_pool"
        outcome["result"]["configuration"] = by_mode["dual_pool"]
        row = cm.raw_row(outcome)
        self.assertEqual((row["L"], row["E"], row["P"], row["tracking_bits"]), ("", "", 15, 480))
        rows = [row]
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        self.assertIn("| P 15 | 480 |", markdown)

    def test_only_the_variant_modes_run_the_variant(self):
        # A base with merge and the pool on changes no other mode: line, region, plain dual,
        # the fixed splits and the bypass modes run with both off.
        base = dict(DEFAULT, dual_merge="lazy", dual_pool_entries=8, dual_pool_ways=4, dual_pool_index="hash",
                    region_victim_probe="region", region_victim_choice="fewest_lines", replacement="tree_plru")
        modes = list(cm.MODES) + list(cm.BYPASS_MODES) + list(cm.VARIANT_MODES)
        experiment = self.experiment(modes=modes, owner_bypass_entries=1, owner_bypass_ways=1, dual_line_shares=[25],
                                     split_filter_bits=8, split_filter_period=16)
        runs = cm.expand(experiment, base)
        self.assertIn("dual_line25", {r["mode"] for r in runs})
        for run in runs:
            config, mode = run["config"], run["mode"]
            self.assertEqual(config["dual_merge"], "lazy" if mode in cm.MERGE_MODES else "none", mode)
            self.assertEqual(config["dual_pool_index"],
                             "hash" if mode in cm.HASH_MODES else cm.SKEW_MODES.get(mode, "modulo"), mode)
            self.assertEqual(config["region_victim_probe"],
                             "region" if mode in cm.REGION_PROBE_MODES else "per_line", mode)
            self.assertEqual(config["region_victim_choice"], "replacement", mode)
            if mode in cm.POOL_MODES:
                self.assertGreater(config["dual_pool_entries"], 0, mode)
            else:
                self.assertEqual((config["dual_pool_entries"], config["dual_pool_ways"]), (0, 1), mode)

    def test_hash_modes(self):
        # docs/metrics.md, Dual variant storage: dual_pool_hash and dual_pool_merge_hash are
        # dual_pool and dual_pool_merge with dual_pool_index: hash at the same P. On a 4-way
        # base, L = 20 gives 16 slots in 4 sets; L = 16 gives 12 slots in 3 sets, which hash
        # cannot index.
        base = dict(DEFAULT, directory_line_ways=4, directory_region_ways=2)
        for line_entries, slots in ((20, 16), (16, 12)):
            _, plain = cm.budget_capacities(base, "dual_pool", line_entries)
            self.assertEqual((plain["dual_pool_entries"], plain["dual_pool_index"]), (slots, "modulo"))
        for mode, merge in (("dual_pool_hash", "none"), ("dual_pool_merge_hash", "lazy")):
            bits, config = cm.budget_capacities(base, mode, 20)
            self.assertEqual((bits, config["dual_pool_entries"], config["dual_pool_ways"], config["dual_merge"],
                              config["dual_pool_index"]), (580, 16, 4, merge, "hash"), mode)
            self.assertEqual(cm.tracking_bits(config), cm.tracking_bits(cm.budget_capacities(base, "dual_pool", 20)[1]))
            with self.assertRaisesRegex(ValueError, "3 sets are not a power of two"):
                cm.budget_capacities(base, mode, 16)
        # One set (the fully associative default) is a power of two.
        self.assertEqual(cm.budget_capacities(DEFAULT, "dual_pool_hash", 16)[1]["dual_pool_ways"], 15)
        # An experiment listing a hashed mode at a budget whose S is not a power of two stops
        # before any run, naming the budget and the mode: on workloads-small-plru, x0.3 gives
        # 8 sets and x0.5 14.
        small = cm.read_flat_config(ROOT / "configs/workloads/workloads-small-plru.yml")
        experiment = self.experiment(modes=["dual", "dual_pool_hash"], budgets={"x0.3": 0.3})
        self.assertEqual({r["config"]["dual_pool_entries"] for r in cm.expand(experiment, small)
                          if r["mode"] == "dual_pool_hash"}, {32})
        with self.assertRaisesRegex(ValueError, "budget x0.5 in dual_pool_hash mode: the pool's 14 sets"):
            cm.expand(dict(experiment, budgets={"x0.3": 0.3, "x0.5": 0.5}), small)

    def test_skew_modes(self):
        # docs/metrics.md, Skewed pool counters: dual_pool_merge_skew and _skew_relocate are
        # dual_pool_merge with the value at the hashed pool's P, under its power-of-two rule,
        # and need a tree_plru base.
        base = dict(DEFAULT, directory_line_ways=4, directory_region_ways=2, replacement="tree_plru")
        hashed = cm.budget_capacities(base, "dual_pool_merge_hash", 20)
        for mode, index in cm.SKEW_MODES.items():
            bits, config = cm.budget_capacities(base, mode, 20)
            self.assertEqual((bits, config["dual_merge"], config["dual_pool_index"]), (hashed[0], "lazy", index), mode)
            self.assertEqual(dict(config, dual_pool_index="hash"), hashed[1], mode)
            with self.assertRaisesRegex(ValueError, f"3 sets are not a power of two, which dual_pool_index: {index}"):
                cm.budget_capacities(base, mode, 16)
            with self.assertRaisesRegex(ValueError, f"{mode} needs a tree_plru base"):
                cm.budget_capacities(dict(base, replacement="round_robin"), mode, 20)
        # The experiment stops before any run, naming the budget and the mode.
        experiment = self.experiment(modes=["dual", "dual_pool_merge_skew"])
        with self.assertRaisesRegex(ValueError, "budget full in dual_pool_merge_skew mode: dual_pool_merge_skew needs"):
            cm.expand(experiment, DEFAULT)
        # The checked-in experiment expands: every budget's S is a power of two.
        mgd = cm.load_experiment(ROOT / "configs/experiments/mgd16-skew.yml")
        runs = cm.expand(mgd, cm.read_flat_config(ROOT / mgd["base_config"]))
        self.assertEqual({(r["mode"], r["config"]["dual_pool_entries"]) for r in runs if r["mode"] in cm.SKEW_MODES},
                         {(m, p) for m in cm.SKEW_MODES for p in (16384, 32768, 65536)})

    def test_skew_summary(self):
        # summary.md's skewed-pool table puts each skewed mode beside dual_pool_merge_hash with
        # the walk per 1,000 records and the labels; raw.csv carries pool_walk.
        rows = []
        for mode in ("dual_pool_merge_hash", "dual_pool_merge_skew_relocate"):
            outcome = fake_outcome("dual", 1, 100)
            outcome["run"]["mode"] = mode
            walk = outcome["result"]["model_only_counters"]["pool_walk"]
            if mode in cm.SKEW_MODES:
                walk.update(free_slot=3, free_slot_after_move=1, expansions=2)
            rows.append(cm.raw_row(outcome))
        self.assertEqual(rows[1]["pool_walk.expansions"], 2)
        entries = cm.summarize(rows)
        summary = {s["mode"]: s for s in entries}
        markdown = cm.summary_markdown("demo", "cmd", rows, entries, [], 0.05, [])
        self.assertIn("Skewed pool: dual_pool_merge with a different hashed row in each way", markdown)
        self.assertIn("relocation is free", markdown)
        self.assertIn(" free slot after move ", markdown)
        operations = rows[1]["read_ops"] + rows[1]["write_ops"]
        self.assertAlmostEqual(summary["dual_pool_merge_skew_relocate"]["pool_walk.expansions_per_1k_median"],
                               1000 * 2 / operations)
        self.assertEqual(summary["dual_pool_merge_hash"]["pool_walk.expansions_per_1k_median"], 0)
        # A raw.csv saved before the skewed pool reads 0 there.
        self.assertIn("pool_walk.victim_after_move", cm.ZERO_IF_MISSING)

    def test_region_probe_modes(self):
        # docs/metrics.md, Region victim probe counters: each mode is its base mode with
        # region_victim_probe: region at the same tables, so the same tracking bits.
        base = dict(DEFAULT, directory_line_ways=4, directory_region_ways=2)
        for mode, base_mode in (("dual_region_probe", "dual"), ("dual_pool_region_probe", "dual_pool"),
                                ("dual_pool_merge_region_probe", "dual_pool_merge")):
            bits, config = cm.budget_capacities(base, mode, 20)
            base_bits, base_config = cm.budget_capacities(base, base_mode, 20)
            self.assertEqual((bits, config["region_victim_probe"]), (base_bits, "region"), mode)
            self.assertEqual(dict(config, region_victim_probe="per_line"), base_config, mode)
        experiment = self.experiment(modes=["dual", "dual_region_probe"])
        runs = {r["mode"]: r["config"] for r in cm.expand(experiment, DEFAULT) if r["budget"] == "full"}

        def row(mode):
            outcome = fake_outcome("dual", 1, 100)
            outcome["run"]["mode"] = mode
            outcome["result"]["configuration"] = runs[mode]
            return cm.raw_row(outcome)

        self.assertEqual([runs[m]["region_victim_probe"] for m in ("dual", "dual_region_probe")], ["per_line", "region"])
        rows = [row("dual"), row("dual_region_probe")]
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        self.assertIn("Region victim probe:", markdown)
        self.assertNotIn("Dual variant:", markdown)

    def test_pool_bypass_budget(self):
        # Budget 496 at L = 16 with 16-line regions. A pool slot is 41 bits, and 42 with the
        # resync's bypass-state bit. The agents' tables take 2 * 4 * 23 = 184 bits, so the pool
        # gets 312: 7 slots, where dual_pool has 12.
        base = dict(DEFAULT, owner_bypass_entries=4, owner_bypass_ways=4, region_lines=16)
        budget, plain = cm.budget_capacities(base, "dual_pool", 16)
        self.assertEqual((budget, plain["dual_pool_entries"], plain["owner_bypass_entries"]), (496, 12, 0))
        _, bypass = cm.budget_capacities(base, cm.POOL_BYPASS, 16)
        self.assertEqual((bypass["mode"], bypass["bypass_resync"], bypass["owner_bypass_entries"],
                          bypass["dual_pool_entries"], bypass["dual_pool_ways"]), ("dual", "held_mask", 4, 7, 7))
        self.assertEqual((cm.tracking_bits(bypass), cm.bypass_table_bits(bypass)), (294, 184))
        # Only the bypass fields and the pool's size differ from dual_pool.
        changed = ("bypass_resync", "owner_bypass_entries", "owner_bypass_ways", "dual_pool_entries",
                   "dual_pool_ways")
        self.assertEqual({k: v for k, v in bypass.items() if k not in changed},
                         {k: v for k, v in plain.items() if k not in changed})
        self.assertTrue(cm.bypass_mode(cm.POOL_BYPASS))
        with self.assertRaisesRegex(ValueError, "needs owner_bypass_entries"):
            cm.budget_capacities(dict(DEFAULT, region_lines=16), cm.POOL_BYPASS, 16)
        # An experiment gives the mode its bypass tables (one entry each, to fit the half budget).
        experiment = self.experiment(modes=["dual_pool", cm.POOL_BYPASS], owner_bypass_entries=1,
                                     owner_bypass_ways=1)
        runs = {r["mode"]: r["config"] for r in cm.expand(experiment, DEFAULT) if r["budget"] == "full"}
        self.assertEqual((runs[cm.POOL_BYPASS]["owner_bypass_entries"], runs[cm.POOL_BYPASS]["bypass_resync"],
                          runs["dual_pool"]["owner_bypass_entries"]), (1, "held_mask", 0))

    def test_fewest_lines_modes(self):
        # docs/metrics.md, Region victim choice counters: each mode is its base mode with
        # region_victim_choice: fewest_lines at the same tables, so the same tracking bits.
        base = dict(DEFAULT, directory_line_ways=4, directory_region_ways=2)
        for mode, base_mode in cm.FEWEST_LINES_MODES.items():
            bits, config = cm.budget_capacities(base, mode, 20)
            base_bits, base_config = cm.budget_capacities(base, base_mode, 20)
            self.assertEqual((bits, config["region_victim_choice"]), (base_bits, "fewest_lines"), mode)
            self.assertEqual(dict(config, region_victim_choice="replacement"), base_config, mode)
        experiment = self.experiment(modes=["dual", "dual_fewest_lines"])
        runs = {r["mode"]: r["config"] for r in cm.expand(experiment, DEFAULT) if r["budget"] == "full"}

        def row(mode):
            outcome = fake_outcome("dual", 1, 100)
            outcome["run"]["mode"] = mode
            outcome["result"]["configuration"] = runs[mode]
            return cm.raw_row(outcome)

        self.assertEqual([runs[m]["region_victim_choice"] for m in ("dual", "dual_fewest_lines")],
                         ["replacement", "fewest_lines"])
        rows = [row("dual"), row("dual_fewest_lines")]
        self.assertIn("region_victims_changed", rows[0])
        summary = cm.summarize(rows)
        self.assertIn("region_victims_changed_per_1k_median", summary[0])
        markdown = cm.summary_markdown("demo", "cmd", rows, summary, [], 0.05, [])
        self.assertIn("Region victim choice:", markdown)
        self.assertNotIn("Region victim probe:", markdown)
        # A raw.csv saved before the counter reads 0 for it: every old victim was replacement's.
        self.assertEqual(cm.missing_value("region_victims_changed", rows[0], DEFAULT), 0)
        # The sectored mode is a region config, which the CXL traffic count does not support.
        self.assertIn("region_sectored_fewest_lines", cm.NOT_LINE_OR_DUAL_MODES)

    def test_variant_summary(self):
        runs = {r["mode"]: r["config"] for r in cm.expand(
            self.experiment(modes=["dual", "dual_pool"], dual_line_shares=[25]), DEFAULT) if r["budget"] == "full"}

        def row(mode, pool_peak=0):
            outcome = fake_outcome("dual", 1, 100)
            outcome["run"]["mode"] = mode
            outcome["result"]["configuration"] = runs[mode]
            outcome["result"]["model_only_counters"]["dual_variant"]["pool_peak_entries_live"] = pool_peak
            return cm.raw_row(outcome)
        # The pool's peak over capacity is its own peak over P, 12 / 15, not the line peak's.
        self.assertEqual(cm.summarize([row("dual_pool", 12)])[0]["peak_pool_over_capacity_median"], 12 / 15)
        # A fixed split alone beside plain dual still gets the dual variant table.
        rows = [row("dual"), row("dual_line25")]
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        self.assertIn("Dual variant:", markdown)
        self.assertIn("| dual_line25 |", markdown.split("Dual variant:")[1])

    def test_only_the_sectored_mode_runs_sectored(self):
        # A base saying sectored, with an owner bypass, changes no other mode, and the
        # sectored mode drops the table, which is inactive with sectored entries.
        base = dict(DEFAULT, region_entry="sectored", owner_bypass_entries=4, owner_bypass_ways=4)
        modes = list(cm.MODES) + ["dual_bypass", "region_sectored"]
        experiment = self.experiment(modes=modes, owner_bypass_entries=1, owner_bypass_ways=1)
        for run in cm.expand(experiment, base):
            config = run["config"]
            self.assertEqual(config["region_entry"], "sectored" if run["mode"] == "region_sectored" else "coarse",
                             run["mode"])
            if run["mode"] == "region_sectored":
                self.assertEqual((config["owner_bypass_entries"], config["owner_bypass_ways"]), (0, 1))
        # The field is inactive outside region mode, so a dual result saying sectored covers no lines.
        outcome = fake_outcome("dual", 1, 100)
        outcome["result"]["configuration"] = dict(outcome["result"]["configuration"], region_entry="sectored")
        self.assertEqual(cm.raw_row(outcome)["lines_covered"], "")

    def test_region_fill_mode(self):
        # region_fill and dual_fill are coarse region and dual mode at their base mode's tables
        # with the fill on (decision 0020 row 14); a base with the fill on changes no other mode.
        modes = list(cm.MODES) + ["region_buffer", "region_sectored", "region_fill", "dual_fill", "software"]
        experiment = self.experiment(modes=modes, owner_bypass_entries=1, owner_bypass_ways=1)
        runs = cm.expand(experiment, dict(DEFAULT, region_fill="region"))
        by_budget = {(r["budget"], r["mode"]): r["config"] for r in runs if r["mode"] != "software"}
        for budget in ("full", "half"):
            for fill_mode, base_mode in (("region_fill", "region"), ("dual_fill", "dual")):
                fill, base = by_budget[budget, fill_mode], by_budget[budget, base_mode]
                self.assertEqual(fill, dict(base, region_fill="region"))
                self.assertEqual((fill["mode"], fill["region_entry"], fill["owner_bypass_entries"]),
                                 (base_mode, "coarse", 0))
        for run in runs:
            if run["mode"] not in ("region_fill", "dual_fill", "software"):
                self.assertEqual(run["config"]["region_fill"], "none", run["mode"])
        # The region-size sweep runs dual_fill once per R, as dual.
        sized = cm.expand(self.experiment(modes=["line", "dual_fill"], region_sizes=[4, 8]), DEFAULT)
        self.assertEqual([(r["mode"], r["region_lines"]) for r in sized[:3]],
                         [("line", ""), ("dual_fill", 4), ("dual_fill", 8)])
        # The summary sets the fill's prefetch reads and unused prefetches beside plain region.
        def row(mode, prefetch, unused):
            outcome = fake_outcome("region", 1, 100)
            outcome["run"]["mode"] = mode
            outcome["result"]["configuration"] = by_budget["full", mode]
            counters = outcome["result"]["counters"]
            counters["traffic_by_opcode"] = dict(counters["traffic_by_opcode"], MemRead={"prefetch": {
                "messages": prefetch, "control_bytes": 10 * prefetch, "payload_bytes": 0,
                "logical_bytes": 10 * prefetch}})
            outcome["result"]["model_only_counters"]["unused_prefetched_lines"] = unused
            return cm.raw_row(outcome)
        rows = [row("region", 0, 0), row("region_fill", 300, 40)]
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        self.assertIn("Region fill:", markdown)
        self.assertIn("| 300 | 40 |", markdown.split("Region fill:")[1])
        rows = [row("dual", 0, 0), row("dual_fill", 200, 30)]
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        section = markdown.split("Region fill:")[1]
        self.assertIn("| 200 | 30 |", section)
        self.assertIn("dual owner bypass with the fill is not run", section)

    def test_hidden_modes(self):
        # line_hidden and dual_hidden take the experiment's filter; every other mode, and the
        # software run, keep the base's off values. With region_sizes line_hidden runs once, as line does.
        modes = list(cm.MODES) + ["line_hidden", "dual_hidden", "software"]
        experiment = self.experiment(modes=modes, hidden_filter_buckets=4, hidden_filter_counter_bits=2)
        runs = cm.expand(experiment, DEFAULT)
        by_budget = {(r["budget"], r["mode"]): r["config"] for r in runs if r["mode"] != "software"}
        self.assertEqual({(c["mode"], c["hidden_filter_buckets"], c["hidden_filter_counter_bits"])
                          for (_, mode), c in by_budget.items() if mode.endswith("_hidden")},
                         {("line", 4, 2), ("dual", 4, 2)})
        for run in runs:
            if not run["mode"].endswith("_hidden"):
                self.assertEqual({k: run["config"][k] for k in cm.HIDDEN_FILTER_OFF}, cm.HIDDEN_FILTER_OFF, run["mode"])
        self.assertEqual(by_budget["full", "line_hidden"]["directory_line_entries"], 15)
        sized = cm.expand(self.experiment(modes=["line", "line_hidden", "dual_hidden"], region_sizes=[4, 8],
                                          hidden_filter_buckets=4, hidden_filter_counter_bits=2), DEFAULT)
        self.assertEqual([(r["mode"], r["region_lines"]) for r in sized[:4]],
                         [("line", ""), ("line_hidden", ""), ("dual_hidden", 4), ("dual_hidden", 8)])
        # The summary reports F beside the tracking bits, and the filter's counters.
        def row(mode, victims):
            outcome = fake_outcome(by_budget["full", mode]["mode"], 1, 100)
            outcome["run"]["mode"] = mode
            outcome["result"]["configuration"] = by_budget["full", mode]
            outcome["result"]["model_only_counters"]["hidden_filter"]["hidden_victims"] = victims
            return cm.raw_row(outcome)
        rows = [row("line", 0), row("line_hidden", 300)]
        self.assertEqual([r["hidden_filter_bits"] for r in rows], [0, 8])
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        self.assertIn("Non-inclusive filter:", markdown)
        self.assertIn("| 15 / - | 473 | 8 |", markdown.split("Non-inclusive filter:")[1])
        self.assertIn("| 300 |", markdown.split("Non-inclusive filter:")[1])

    def test_region_sizes(self):
        modes = ["line", "region", "region_sectored", "dual", "dual_pool", "software"]
        plain = cm.expand(self.experiment(modes=modes), DEFAULT)
        runs = cm.expand(self.experiment(modes=modes, region_sizes=[4, 8]), DEFAULT)
        # Per workload, seed, budget and grant: line once, then four modes at each of two
        # sizes; then the software run once per workload and seed.
        self.assertEqual(len(runs), 2 * 2 * (2 * 2 * (1 + 4 * 2) + 1))
        self.assertEqual([(r["mode"], r["region_lines"]) for r in runs[:5]],
                         [("line", ""), ("region", 4), ("region_sectored", 4), ("dual", 4), ("dual_pool", 4)])
        self.assertEqual(runs[1]["run_id"], "handoff-tiny.s1.full.r4.exclusive.region")
        self.assertEqual(runs[0]["run_id"], "handoff-tiny.s1.full.exclusive.line")
        software = [r for r in runs if r["mode"] == "software"]
        self.assertEqual({(r["region_lines"], r["config"]["region_lines"]) for r in software}, {("", 4)})
        budgets = {r["budget"]: r["budget_bits"] for r in plain if r["mode"] == "line"}
        for run in runs:
            if run["mode"] == "software":
                continue
            config = run["config"]
            self.assertEqual(run["budget_bits"], budgets[run["budget"]])  # the same at every R
            self.assertEqual(config["region_lines"], run["region_lines"] or DEFAULT["region_lines"])
            self.assertLessEqual(cm.tracking_bits(config), run["budget_bits"])
            factor = run["budget_factor"]
            size_base = dict(DEFAULT, region_lines=config["region_lines"])
            _, expected = cm.budget_capacities(size_base, run["mode"], cm.budget_line_entries(DEFAULT, factor))
            self.assertEqual({k: config[k] for k in cm.CONFIG_FIELDS if k not in ("read_grant", "seed")},
                             {k: expected[k] for k in cm.CONFIG_FIELDS if k not in ("read_grant", "seed")})
        # Without the key, no run has a region size and the run ids are as before.
        self.assertFalse(any("region_lines" in r or ".r4." in r["run_id"] for r in plain))
        self.assertEqual(plain[1]["run_id"], "handoff-tiny.s1.full.exclusive.region")
        # A size that leaves a mode no set stops the expansion, naming the size: a 128-line
        # sectored entry (1 + T'_R + 128 * 3 bits) does not fit default.yml's 248-bit half budget.
        with self.assertRaisesRegex(ValueError, "budget half in region_sectored mode with 128-line regions"):
            cm.expand(self.experiment(modes=["region_sectored"], region_sizes=[4, 128]), DEFAULT)
        # raw.csv names each run's region size, blank for line and software.
        for run in (runs[0], runs[1], software[0]):
            outcome = fake_outcome(run["config"]["mode"], 1, 100)
            outcome["run"] = run
            outcome["result"]["configuration"] = run["config"]
            self.assertEqual(cm.raw_row(outcome)["region_lines"], run["region_lines"])
            self.assertEqual(list(cm.raw_row(outcome))[10], "region_lines")
        self.assertNotIn("region_lines", cm.raw_row(fake_outcome("line", 1, 100)))

    def test_region_size_summary(self):
        runs = {(r["mode"], r["region_lines"]): r for r in cm.expand(
            self.experiment(modes=["line", "region"], region_sizes=[4, 8], read_grants=["exclusive"]), DEFAULT)
            if r["budget"] == "full"}
        rows = []
        for (mode, size), run in runs.items():
            for seed in (1, 2):
                outcome = fake_outcome(mode, seed, 100 if mode == "line" else 40 + size)
                outcome["run"] = dict(run, seed=seed, workload="w")
                outcome["result"]["configuration"] = run["config"]
                rows.append(cm.raw_row(outcome))
        summary = {(e["mode"], e["region_lines"]): e for e in cm.summarize(rows, budgets={"full": 1}, seeds=2)}
        self.assertEqual(set(summary), {("line", ""), ("region", 4), ("region", 8)})
        self.assertEqual(summary["region", 8]["directory_demand_lookups_per_1k_ratio_to_line"], 0.48)
        self.assertEqual(summary["region", 4]["smallest_sufficient_budget"], "full")
        self.assertEqual(list(summary["line", ""])[:7],
                         ["workload", "synthetic", "pattern", "mode", "read_grant", "budget", "region_lines"])
        markdown = cm.summary_markdown("demo", "cmd", rows, list(summary.values()), [], 0.05, [])
        self.assertIn("| grant | budget | R | mode | L / E |", markdown)
        self.assertIn("| exclusive | full | 8 | region |", markdown)
        self.assertIn("| exclusive | full | - | line |", markdown)
        self.assertIn("| grant | R | line | region |", markdown)
        self.assertEqual(len(re.findall(r"^\| exclusive \| [48] \| full \(13; full: 13\) \| full", markdown, re.M)), 2)

    def test_flat_config_text_is_flat_subset(self):
        run = cm.expand(self.experiment(), DEFAULT)[1]
        lines = cm.flat_config_text(run).splitlines()
        self.assertTrue(all(FLAT_LINE.match(line) for line in lines), lines)
        self.assertEqual(len([l for l in lines if not l.startswith("#")]), 44)
        self.assertEqual(cm.yaml.safe_load(cm.flat_config_text(run)), run["config"])

    def test_experiment_files_load(self):
        for name in ("mode-compare", "mode-compare-tiny"):
            experiment = cm.load_experiment(ROOT / f"configs/experiments/{name}.yml")
            base = cm.read_flat_config(ROOT / experiment["base_config"])
            runs = cm.expand(experiment, base)
            self.assertEqual(len(runs), len(experiment["workloads"]) * len(experiment["seeds"]) * 12)
        full = cm.load_experiment(ROOT / "configs/experiments/mode-compare.yml")
        self.assertEqual(len(cm.expand(full, SMALL)), 324)
        cxl = cm.load_experiment(ROOT / "configs/experiments/cxl-cache.yml")
        self.assertTrue(cxl["cxl_traffic"])
        self.assertEqual(cxl["cxl_home"], "host")  # the default
        self.assertEqual({r["mode"] for r in cm.expand(cxl, SMALL)}, {"line", "dual"})
        directory = Path(tempfile.mkdtemp(prefix="dgc-compare-test-"))
        self.addCleanup(shutil.rmtree, directory)
        path = directory / "e.yml"
        text = (ROOT / "configs/experiments/cxl-cache.yml").read_text()
        path.write_text(text + "cxl_home: device\n")
        self.assertEqual(cm.load_experiment(path)["cxl_home"], "device")
        for bad, error in ((text + "cxl_home: both\n", "cxl_home must be host or device"),
                           (text.replace("cxl_traffic: true", "cxl_home: host"), "cxl_home needs cxl_traffic"),
                           (text.replace("cxl_traffic: true", "cxl_traffic: false\ncxl_home: device"),
                            "cxl_home needs cxl_traffic")):
            path.write_text(bad)
            with self.assertRaisesRegex(ValueError, error):
                cm.load_experiment(path)

    def test_new_experiment_files_load(self):
        # 9 workloads x 3 seeds x (5 budgets x 3 directory modes + 1 software run).
        # workloads-v2-bypass: 9 workloads x 3 seeds x 3 budgets x 3 dual variants.
        # The sectored files: 4 directory modes and no software run.
        # workloads-v2-variant: 4 budgets x (5 listed modes + 2 fixed splits).
        for name, runs in (("workloads-v2", 9 * 3 * 16), ("agents4-tiny", 5 * 3 * 13),
                           ("workloads-v2-bypass", 9 * 3 * 9), ("workloads-v2-sectored", 9 * 3 * 5 * 4),
                           ("agents4-tiny-sectored", 5 * 3 * 4 * 4), ("workloads-v2-variant", 9 * 3 * 4 * 7)):
            with self.subTest(name):
                experiment = cm.load_experiment(ROOT / f"configs/experiments/{name}.yml")
                base = cm.read_flat_config(ROOT / experiment["base_config"])
                self.assertEqual(len(cm.expand(experiment, base)), runs)

    def test_fractional_budgets_and_threshold_load(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-compare-test-"))
        self.addCleanup(shutil.rmtree, directory)
        good = (ROOT / "configs/experiments/mode-compare-tiny.yml").read_text()
        path = directory / "e.yml"
        path.write_text(good)
        self.assertEqual(cm.load_experiment(path)["sufficient_threshold"], 0.05)  # the default
        path.write_text(good.replace("half: 0.5", "half: 0.125") + "sufficient_threshold: 0.1\n")
        experiment = cm.load_experiment(path)
        self.assertEqual((experiment["budgets"]["half"], experiment["sufficient_threshold"]), (0.125, 0.1))
        for text in (good.replace("full: 1", "full: -0.5"), good.replace("full: 1", "full: true"),
                     good + "sufficient_threshold: -0.01\n", good + "sufficient_threshold: five\n"):
            with self.subTest(text=text[-40:]):
                path.write_text(text)
                with self.assertRaises(ValueError):
                    cm.load_experiment(path)

    def test_rejects_bad_experiments(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-compare-test-"))
        self.addCleanup(shutil.rmtree, directory)
        good = (ROOT / "configs/experiments/mode-compare-tiny.yml").read_text()
        for name, text in (("unknown key", good + "extra: 1\n"),
                           ("bad CXL flag", good + "cxl_traffic: 1\n"),
                           ("CXL with region mode", good + "cxl_traffic: true\n"),
                           ("CXL with broadcast mode", good.replace("[line, region, dual]", "[line, broadcast]")
                            + "cxl_traffic: true\n"),
                           ("CXL with owner bypass", good.replace("[line, region, dual]", "[line, dual_bypass]")
                            + "owner_bypass_entries: 4\nowner_bypass_ways: 4\ncxl_traffic: true\n"),
                           ("CXL with uncached accelerators",
                            good.replace("[line, region, dual]", "[line, dual_uncached]") + "cxl_traffic: true\n"),
                           ("CXL with the dual region fill",
                            good.replace("[line, region, dual]", "[line, dual, dual_fill]") + "cxl_traffic: true\n"),
                           ("bad mode", good.replace("[line, region, dual]", "[line, bogus]")),
                           ("bad workload", good.replace("handoff-tiny", "nope-tiny")),
                           ("bad budget", good.replace("full: 1", "full: 0")),
                           ("bad seeds", good.replace("seeds: [1]", "seeds: []")),
                           ("bypass mode without a table", good.replace("[line, region, dual]", "[dual_bypass]")),
                           ("region buffer mode without a table",
                            good.replace("[line, region, dual]", "[region, region_buffer_charged]")),
                           ("bypass entries not a multiple of ways",
                            good + "owner_bypass_entries: 3\nowner_bypass_ways: 2\n"),
                           ("line share of 0", good + "dual_line_shares: [0]\n"),
                           ("line share of 100", good + "dual_line_shares: [100]\n"),
                           ("line share not a list", good + "dual_line_shares: 25\n"),
                           ("fixed-split mode listed", good.replace("[line, region, dual]", "[dual_line25]")),
                           ("duplicate seed", good.replace("seeds: [1]", "seeds: [1, 1]")),
                           ("duplicate mode", good.replace("[line, region, dual]", "[line, line]")),
                           ("duplicate line share", good + "dual_line_shares: [25, 25]\n"),
                           ("workloads without seeds", good.replace("seeds: [1]\n", "")),
                           ("region size not a power of two", good + "region_sizes: [4, 12]\n"),
                           ("region size 0", good + "region_sizes: [0]\n"),
                           ("no region sizes", good + "region_sizes: []\n"),
                           ("duplicate region size", good + "region_sizes: [8, 8]\n"),
                           ("negative warm-up", good + "warmup_records: -1\n"),
                           ("time series not an integer", good + "timeseries_every: 2.5\n"),
                           ("split mode without filter keys", good.replace("[line, region, dual]", "[dual_bypass_split]")
                            + "owner_bypass_entries: 4\nowner_bypass_ways: 4\n"),
                           ("split mode without a period",
                            good.replace("[line, region, dual]", "[dual_bypass_resync_split_charged]")
                            + "owner_bypass_entries: 4\nowner_bypass_ways: 4\nsplit_filter_bits: 8\n"),
                           ("split mode with a zero filter",
                            good.replace("[line, region, dual]", "[dual_bypass_split]")
                            + "owner_bypass_entries: 4\nowner_bypass_ways: 4\nsplit_filter_bits: 0\n"
                              "split_filter_period: 8\n"),
                           ("split filter not a power of two", good + "split_filter_bits: 12\n"),
                           ("split filter over 2^24", good + "split_filter_bits: 33554432\n"),
                           ("bloom sizes without a table", good + "bypass_filter_sizes: [8]\n"),
                           ("bloom size not a power of two",
                            good + "owner_bypass_entries: 4\nowner_bypass_ways: 4\nbypass_filter_sizes: [12]\n"),
                           ("bloom size 0", good + "owner_bypass_entries: 4\nowner_bypass_ways: 4\nbypass_filter_sizes: [0]\n"),
                           ("bloom size over 2^24",
                            good + "owner_bypass_entries: 4\nowner_bypass_ways: 4\nbypass_filter_sizes: [33554432]\n"),
                           ("duplicate bloom size",
                            good + "owner_bypass_entries: 4\nowner_bypass_ways: 4\nbypass_filter_sizes: [8, 8]\n"),
                           ("bloom mode listed", good.replace("[line, region, dual]", "[dual_bypass_bloom8]")
                            + "owner_bypass_entries: 4\nowner_bypass_ways: 4\n"),
                           ("hidden mode without filter keys", good.replace("[line, region, dual]", "[line_hidden]")),
                           ("hidden mode without counter bits",
                            good.replace("[line, region, dual]", "[dual_hidden]") + "hidden_filter_buckets: 4\n"),
                           ("hidden mode with no buckets", good.replace("[line, region, dual]", "[line_hidden]")
                            + "hidden_filter_buckets: 0\nhidden_filter_counter_bits: 4\n"),
                           ("hidden buckets not a power of two", good + "hidden_filter_buckets: 12\n"),
                           ("hidden buckets over 65,536", good + "hidden_filter_buckets: 131072\n"),
                           ("hidden counter bits 0", good + "hidden_filter_counter_bits: 0\n"),
                           ("hidden counter bits 9", good + "hidden_filter_counter_bits: 9\n"),
                           ("split period 0", good + "split_filter_period: 0\n"),
                           ("split period 2^32", good + "split_filter_period: 4294967296\n")):
            with self.subTest(name):
                path = directory / "bad.yml"
                path.write_text(text)
                with self.assertRaises(ValueError):
                    cm.load_experiment(path)


COUNTERS = {
    "read_ops": 600, "write_ops": 400, "handoff_ops": 7, "cache_read_hits": 0, "cache_write_hits": 0,
    "cache_data_misses": 0, "cache_permission_misses": 5, "directory_demand_lookups": 100,
    "directory_release_lookups": 0, "memory_line_reads": 50, "memory_line_writes": 20,
    "downgraded_lines": 10, "invalidated_lines": {"coherence": 30, "cache_replacement": 4,
                                                  "directory_replacement": 2, "split_replacement": 0,
                                                  "software": 0},
    "dirty_writeback_lines": {"coherence": 8, "cache_replacement": 1, "directory_replacement": 1,
                              "split_replacement": 0, "software": 0},
    "false_invalidated_lines": 6, "collateral_downgraded_lines": 3, "line_directory_evictions": 2,
    "region_directory_evictions": 0, "peak_line_entries_live": 10, "peak_region_entries_live": 0,
    "split_line_allocations": 0, "split_owner_transfers": 0, "empty_probe_targets": 0,
    # The traffic entries the summaries read: 30 messages and 500 logical bytes in all.
    "traffic_by_opcode": {"MemRead": {"prefetch": {"messages": 0, "control_bytes": 0, "payload_bytes": 0,
                                                   "logical_bytes": 0}},
                          **{op: {"coherence": {"messages": messages, "control_bytes": 10 * messages,
                                                "payload_bytes": 0, "logical_bytes": 10 * messages}}
                             for op, messages in (("ProbeS", 12), ("ProbeI", 8))}},
    "traffic_by_link": {link: {"messages": messages, "control_bytes": 10 * messages,
                               "payload_bytes": payload, "logical_bytes": 10 * messages + payload}
                        for link, messages, payload in (("cache_to_directory", 20, 0), ("directory_to_cache", 10, 200),
                                                        ("cache_to_cache", 0, 0), ("directory_to_memory", 0, 0),
                                                        ("memory_to_directory", 0, 0))},
}
STATS = {"agent_count": 2, "region_lines": 4, "lines_touched": 40, "lines_touched_by_agent": [30, 20],
         "lines_touched_by_both": 10, "regions_touched": 12, "regions_touched_by_both": 6,
         "regions_touched_by_both_without_shared_line": 2, "mean_lines_per_region": 40 / 12,
         "max_lines_per_region": 4}


def fake_outcome(mode, seed, lookups, workload="w", grant="exclusive", budget="full"):
    config = dict(DEFAULT, mode=mode, seed=seed, read_grant=grant)
    counters = {k: dict(v) if isinstance(v, dict) else v for k, v in COUNTERS.items()}
    counters["directory_demand_lookups"] = lookups
    if mode == "region":
        counters["peak_line_entries_live"], counters["peak_region_entries_live"] = 0, 3
        counters["line_directory_evictions"], counters["region_directory_evictions"] = 0, 5
    run = {"workload": workload, "seed": seed, "mode": mode, "read_grant": grant, "budget": budget,
           "budget_factor": 1, "budget_bits": 496, "run_id": f"{workload}.s{seed}.{budget}.{grant}.{mode}"}
    return {"run": run, "result_path": ROOT / f"runs/fake/{run['run_id']}/result.json",
            "trace": {"manifest": {"synthetic": True, "pattern": "p", "preset": {"sha256": "ab"},
                                   "trace": {"sha256": f"cd{seed}"}, "trace_statistics": STATS}},
            "result": {"backend": "model", "completed_records": 1007,
                       "warmup": {"records": 0, "read_ops": 0, "write_ops": 0, "handoff_ops": 0},
                       "configuration": config,
                       "counters": counters, "model_only_counters": model_only_counters(),
                       "provenance": {"full_check_every": 1000}}}


def model_only_counters(**data_causes):
    """Coherence-caused: data 3 + 2 + 4 + 1 + 0, permission 1 + 2, so 13."""
    data = {"cold": 10, "cache_replacement": 5, "coherence": 3, "false_invalidation": 2,
            "directory_replacement": 4, "split_replacement": 1, "software": 0, "self_invalidation": 0,
            "mode_switch": 0} | data_causes
    return {"data_miss_causes": data,
            "permission_miss_causes": {"shared_grant": 2, "coherence": 1, "collateral_downgrade": 2,
                                       "sharer_present": 0, "region_sharer": 0},
            "bypass_eligible_lookups": 20, "owner_region_lookups": 30,
            "bypass": {"bypassed_misses": 0, "bypass_grants": 0, "bypass_grants_refused": 0,
                       "bypass_revocations": {"split": 0, "region_replacement": 0}, "bypass_stale_probes": 0,
                       "bypass_sweep_probes": 0, "bypass_unseen_releases": 0, "bypass_table_evictions": 0,
                       "bypass_filter_skips": 0, "bypass_grants_filtered": 0, "bypass_filter_clears": 0},
            "dual_variant": {"line_entry_merges": 0, "unmerged_single_sharer_victims": 0, "merged_line_upgrades": 0,
                             "pool_peak_entries_live": 0, "region_entries_evicted_by_splits": 0,
                             "line_entries_evicted_by_region_allocations": 0},
            "directory_line_probes": {"demand": 100, "release": 0, "internal": 0},
            "directory_region_probes": {"demand": 0, "release": 0, "internal": 0},
            "unused_prefetched_lines": 0,
            "hidden_filter": {"hidden_victims": 0, "hidden_victim_copies": 0, "hidden_overflow_victims": 0,
                              "hidden_releases": 0, "hidden_searches": 0, "hidden_search_holders": 0,
                              "hidden_requester_copies": 0, "hidden_empty_searches": 0,
                              "hidden_line_allocations": 0, "peak_hidden_copies": 0},
            **dict.fromkeys(("line_entries_live_sum", "region_entries_live_sum", "cached_lines_live_sum",
                             "cached_regions_live_sum", "line_entry_allocations", "region_entry_allocations"), 0),
            "directory_victims_empty": {"line": 0, "region": 0},
            "region_victim_cached_lines": dict.fromkeys(cm.VICTIM_BUCKETS, 0),
            "demand_by_role": {role: {**dict.fromkeys(("read_ops", "write_ops", "cache_data_misses",
                                                       "cache_permission_misses", "directory_demand_lookups"), 0),
                                      "data_miss_causes": dict.fromkeys(data, 0),
                                      "permission_miss_causes": dict.fromkeys(cm.PERMISSION_MISS_CAUSES, 0)}
                               for role in cm.ROLES},
            "accelerator_link": {role: {link: dict.fromkeys(("messages", "payload_bytes", "logical_bytes"), 0)
                                        for link in cm.LINKS} for role in cm.ROLES},
            "accelerator_back_invalidations": dict.fromkeys(cm.ROLES, 0),
            "region_entry_allocations_by_role": dict.fromkeys(cm.ROLES, 0),
            **{key: {role: {"cpu_owner": 0, "accelerator_owner": 0} for role in cm.ROLES}
               for key in ("splits_by_role", "split_owner_transfers_by_role")},
            "region_victims_changed": 0,
            "by_declared_policy": {**{policy: dict.fromkeys(cm.POLICY_COUNTERS, 0) for policy in cm.DECLARED_POLICIES},
                                   "software_handoff_ops": 0},
            "pool_walk": {name.removeprefix("pool_walk."): 0 for name in cm.POOL_WALK},
            "mode_switch": {"switches": 0, "recalled_entries": {"line": 0, "region": 0}, "invalidated_lines": 0,
                            "dirty_writeback_lines": 0, "empty_probe_targets": 0,
                            "traffic_by_link": {link: dict.fromkeys(("messages", "payload_bytes", "logical_bytes"), 0)
                                                for link in cm.LINKS}}}


class AggregationTest(unittest.TestCase):
    def setUp(self):
        self.outcomes = [fake_outcome(mode, seed, lookups)
                         for seed in (1, 2, 3)
                         for mode, lookups in (("line", 100 * seed), ("region", 50 * seed))]
        self.rows = [cm.raw_row(o) for o in self.outcomes]
        self.summary = {(s["mode"]): s for s in cm.summarize(self.rows)}

    def test_cxl_traffic_is_aggregated_by_cause_and_direction(self):
        rows = []
        for mode, replacement_snoops in (("line", 6), ("dual", 2)):
            outcome = fake_outcome(mode, 1, 100)
            events = {op: dict.fromkeys(cm.CAUSES, 0) for op in ("GetS", "GetM", "ProbeS", "ProbeI")}
            events["GetS"]["coherence"] = 10
            events["ProbeS"]["coherence"] = 1
            events["ProbeI"]["directory_replacement"] = replacement_snoops - 1
            events["ProbeI"]["split_replacement"] = 1
            outcome["result"]["cxl_traffic"] = {
                "home": "host", "events_by_opcode": events, "host_to_device_payload_bytes": 640,
                "device_to_host_payload_bytes": 128,
            }
            rows.append(cm.raw_row(outcome))
        self.assertEqual(rows[0]["cxl_home"], "host")
        self.assertNotIn("cxl_traffic.home", rows[0])

        line, dual = cm.summarize(rows)
        self.assertEqual(line["cxl_home"], "host")
        self.assertEqual(line["cxl_traffic.requests_per_1k_median"], 10)
        self.assertEqual(line["cxl_traffic.snoops_per_1k_median"], 7)
        self.assertEqual(dual["cxl_traffic.replacement_snoops_per_1k_median"], 2)
        self.assertAlmostEqual(dual["cxl_traffic.replacement_snoops_per_1k_ratio_to_line"], 1 / 3)
        self.assertEqual(dual["cxl_traffic.device_to_host_payload_bytes_per_1k_median"], 128)
        self.assertIn("replacement snoops", cm.summary_markdown("cxl", "cmd", rows, [line, dual], [], 0.05, []))
        self.assertNotIn("device-homed", cm.summary_markdown("cxl", "cmd", rows, [line, dual], [], 0.05, []))

        # The device placement is labeled, and saved files with both placements are not summarized together.
        device_rows = [dict(row, cxl_home="device") for row in rows]
        markdown = cm.summary_markdown("cxl", "cmd", device_rows, cm.summarize(device_rows), [], 0.05, [])
        self.assertIn("device-homed (HDM-DB-like) placement", markdown)
        directory = Path(tempfile.mkdtemp(prefix="dgc-compare-test-"))
        self.addCleanup(shutil.rmtree, directory)
        experiment = cm.load_experiment(ROOT / "configs/experiments/cxl-cache.yml")
        base = cm.read_flat_config(ROOT / experiment["base_config"])
        for row in rows + device_rows:
            row["workload"] = "handoff-tiny"
        host_csv, device_csv, old_csv = directory / "host.csv", directory / "device.csv", directory / "old.csv"
        cm.write_csv(host_csv, rows)
        cm.write_csv(device_csv, [dict(row, seed=2) for row in device_rows])
        cm.write_csv(old_csv, [{k: v for k, v in dict(row, seed=3).items() if k != "cxl_home"} for row in rows])
        with self.assertRaisesRegex(ValueError, "different cxl_home"):
            cm.read_saved_rows([host_csv, device_csv], experiment, base)
        merged = cm.read_saved_rows([host_csv, old_csv], experiment, base)
        self.assertEqual({row["cxl_home"] for row in merged}, {"host"})

    def test_broadcast_rows_and_summary(self):
        # The fixture's 20 coherence probes per 1,000 records, 5 of them empty in broadcast mode.
        outcome = fake_outcome("broadcast", 1, 0, budget="")
        outcome["run"].update(budget_factor="", budget_bits=0, run_id="w.s1.exclusive.broadcast")
        outcome["result"]["counters"]["empty_probe_targets"] = 5
        outcome["result"]["model_only_counters"]["oracle_line_private_misses"] = 2
        outcome["result"]["model_only_counters"]["oracle_region_private_misses"] = 1
        row = cm.raw_row(outcome)
        self.assertEqual((row["mode"], row["read_grant"], row["budget"], row["L"], row["E"], row["P"],
                          row["tracking_bits"], row["budget_bits"]), ("broadcast", "exclusive", "", "", "", "", 0, 0))
        rows = [cm.raw_row(fake_outcome("line", 1, 100)), row]
        line, broadcast = cm.summarize(rows)
        self.assertEqual(broadcast["coherence_probes_per_1k_median"], 20)
        self.assertEqual(broadcast["unnecessary_probe_share_median"], 5 / 20)
        self.assertEqual(broadcast["oracle_line_private_share_median"], 2 / 5)  # 5 permission misses
        self.assertIsNone(line["unnecessary_probe_share_median"])  # only broadcast probes every agent
        self.assertIsNone(broadcast["cache_misses.total_per_1k_ratio_to_line"])  # no budget, so no cell
        self.assertEqual((broadcast["smallest_sufficient_budget"], broadcast["smallest_sufficient_incomplete"]),
                         ("", ""))
        text = cm.summary_markdown("b", "cmd", rows, [line, broadcast], [], 0.05, [])
        self.assertIn("| exclusive | - | broadcast | - / - | 0 |", text)
        self.assertIn("Broadcast baseline, exclusive (medians): probes 20, empty probes 5, unnecessary probe share "
                      "0.25, per-request share 0.4.", text)
        # Broadcast over line at line's (exclusive, full): the same counters, so every ratio is 1.
        self.assertIn("| full | 1 | 1 | 1 | 1 | 1 | 1 |", text)
        self.assertNotIn("derived from line mode", text)

    def test_raw_row_keeps_counters_and_details(self):
        row = self.rows[0]
        self.assertEqual((row["workload"], row["seed"], row["mode"], row["tracking_bits"],
                          row["L"], row["E"], row["budget_bits"]), ("w", 1, "line", 496, 16, "", 496))
        self.assertEqual(row["invalidated_lines.coherence"], 30)
        self.assertEqual(row["dirty_writeback_lines.cache_replacement"], 1)
        self.assertEqual(row["trace_lines_touched_by_agent_agent1"], 20)
        self.assertEqual((row["trace_sha256"], row["full_check_every"], row["backend"]), ("cd1", 1000, "model"))
        self.assertEqual((row["warmup_records"], row["directory_line_probes.demand"]), (0, 100))
        self.assertEqual(self.rows[1]["tracking_bits"], 116)
        self.assertEqual((self.rows[1]["L"], self.rows[1]["E"]), ("", 4))
        self.assertEqual(row["result_path"], "runs/fake/w.s1.full.exclusive.line/result.json")

    def test_raw_row_flattens_v4_counters(self):
        counters = dict(COUNTERS, forwarded_lines=1, permission_only_grants=2, silent_evictions=3,
                        empty_probe_targets=4,
                        traffic_by_opcode={"GetS": {"coherence": {"messages": 5, "control_bytes": 40,
                                                                  "payload_bytes": 0, "logical_bytes": 40},
                                                    "software": {"messages": 0, "control_bytes": 0,
                                                                 "payload_bytes": 0, "logical_bytes": 0}}},
                        traffic_by_link={"cache_to_directory": {"messages": 5, "control_bytes": 40,
                                                                "payload_bytes": 0, "logical_bytes": 40}})
        flat = cm.flatten_counters(counters)
        self.assertEqual(flat["silent_evictions"], 3)
        self.assertEqual(flat["invalidated_lines.coherence"], 30)
        self.assertEqual(flat["traffic_by_opcode.GetS.coherence.control_bytes"], 40)
        self.assertEqual(flat["traffic_by_opcode.GetS.software.messages"], 0)
        self.assertEqual(flat["traffic_by_link.cache_to_directory.logical_bytes"], 40)
        self.assertFalse(any(isinstance(v, dict) for v in flat.values()))
        outcome = fake_outcome("line", 1, 100)
        outcome["result"]["counters"] = counters
        self.assertEqual(cm.raw_row(outcome)["traffic_by_link.cache_to_directory.messages"], 5)

    def test_median_min_max_per_thousand_operations(self):
        # Operations are 1,000 per run, so per-1k equals the count; seeds give 100, 200, 300.
        line = self.summary["line"]
        self.assertEqual([line[f"directory_demand_lookups_per_1k_{s}"] for s in ("median", "min", "max")],
                         [200, 100, 300])
        self.assertEqual(line["invalidated_lines.total_per_1k_median"], 36)
        self.assertEqual(line["dirty_writeback_lines.total_per_1k_median"], 10)
        self.assertEqual(line["false_invalidated_lines_per_1k_median"], 6)
        # Messages and logical bytes sum every link.
        self.assertEqual((line["messages.total_per_1k_median"], line["logical_bytes.total_per_1k_median"]), (30, 500))
        self.assertEqual(line["seeds"], 3)

    def test_ratio_to_line_uses_medians(self):
        region = self.summary["region"]
        self.assertEqual(region["directory_demand_lookups_per_1k_ratio_to_line"], 0.5)
        self.assertEqual(self.summary["line"]["directory_demand_lookups_per_1k_ratio_to_line"], 1)
        self.assertAlmostEqual(region["tracking_bits_ratio_to_line"], 116 / 496)
        # Line mode has zero region evictions, so that ratio is undefined and left blank.
        self.assertIsNone(region["region_directory_evictions_per_1k_ratio_to_line"])
        self.assertEqual(region["directory_evictions.total_per_1k_median"], 5)

    def test_peak_over_capacity_per_table(self):
        self.assertEqual(self.summary["line"]["peak_line_over_capacity_median"], 10 / 16)
        self.assertIsNone(self.summary["line"]["peak_region_over_capacity_median"])
        self.assertEqual(self.summary["region"]["peak_region_over_capacity_median"], 3 / 4)
        self.assertIsNone(self.summary["region"]["peak_line_over_capacity_median"])

    def test_groups_do_not_mix_grants_or_budgets(self):
        rows = self.rows + [cm.raw_row(fake_outcome("line", 1, 7, grant="shared", budget="half"))]
        groups = cm.summarize(rows)
        self.assertEqual(len(groups), 3)
        other = next(g for g in groups if g["budget"] == "half")
        self.assertEqual((other["seeds"], other["directory_demand_lookups_per_1k_median"]), (1, 7))

    def test_outputs(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-compare-test-"))
        self.addCleanup(shutil.rmtree, directory)
        experiment_path = ROOT / "configs/experiments/mode-compare-tiny.yml"
        build_info = directory / "model_runner.build.json"
        build_info.write_text("{}")
        failed = {"run": fake_outcome("dual", 1, 1)["run"], "trace": {},
                  "failure": {"run_id": "w.s1.full.exclusive.dual", "stage": "execute",
                              "message": "boom", "path": "runs/fake/failure.json"}}
        args = type("Args", (), {"build_info": str(build_info), "original_binary": "model_runner",
                                  "jobs": 2})()
        completed, failures = cm.write_results(
            directory / "demo", experiment_path, cm.load_experiment(experiment_path),
            self.outcomes + [failed], "python scripts/compare_modes.py --experiment x", args,
            {"started": "2026-11-13T00:00:00+00:00", "wall": 1.234})
        self.assertEqual((completed, len(failures)), (6, 1))
        self.assertEqual(sorted(p.name for p in (directory / "demo").iterdir()),
                         ["deciders.csv", "deciders_by_cell.csv", "experiment.yml", "raw.csv", "run-details.json",
                          "summary.csv", "summary.md"])
        with open(directory / "demo/raw.csv", newline="") as handle:
            raw = list(csv.DictReader(handle))
        self.assertEqual(len(raw), 6)  # the failed run is not in the table
        self.assertNotIn("dual", {r["mode"] for r in raw})
        with open(directory / "demo/summary.csv", newline="") as handle:
            summary = list(csv.DictReader(handle))
        self.assertEqual([r["mode"] for r in summary], ["line", "region"])
        self.assertEqual(summary[0]["directory_demand_lookups_per_1k_median"], "200")
        markdown = (directory / "demo/summary.md").read_text()
        for expected in ("model only", "Command: `python scripts/compare_modes.py --experiment x`",
                         "## w", "Failed runs", "boom"):
            self.assertIn(expected, markdown)


class SoftwareColumnTest(unittest.TestCase):
    def runs(self, workloads=("handoff-tiny", "random-tiny")):
        experiment = ExpansionTest.experiment(self, workloads=list(workloads),
                                              modes=["line", "region", "dual", "software"])
        return cm.expand(experiment, DEFAULT)

    def test_one_software_run_per_workload_and_seed(self):
        runs = self.runs(["handoff-tiny"])
        software = [r for r in runs if r["mode"] == "software"]
        # 2 seeds x (2 budgets x 2 grants x 3 modes + 1 software run).
        self.assertEqual((len(runs), len(software)), (2 * 13, 2))
        for run in software:
            self.assertEqual(run["run_id"], f"handoff-tiny.s{run['seed']}.software")
            self.assertEqual((run["budget"], run["budget_factor"], run["read_grant"], run["budget_bits"]),
                             ("", "", "", 0))
            self.assertEqual(cm.tracking_bits(run["config"]), 0)
            # No budget expansion: every field but mode and seed is the base config's.
            self.assertEqual(run["config"], dict(DEFAULT, mode="software", seed=run["seed"]))
            self.assertIn("software mode, no directory", cm.flat_config_text(run))
        self.assertEqual(runs[12]["mode"], "software")  # after seed 1's budgets

    def test_no_software_run_for_random(self):
        runs = self.runs()
        self.assertFalse(cm.has_software_trace("random-tiny"))
        self.assertTrue(cm.has_software_trace("handoff-tiny"))
        self.assertEqual({r["workload"] for r in runs if r["mode"] == "software"}, {"handoff-tiny"})
        self.assertEqual(len([r for r in runs if r["workload"] == "random-tiny"]), 2 * 12)

    def test_software_rows_and_summary(self):
        software = fake_outcome("software", 1, 0, budget="", grant="")
        software["run"].update(budget_factor="", budget_bits=0, run_id="w.s1.software")
        software["result"]["model_only_counters"] = model_only_counters(
            coherence=0, false_invalidation=0, directory_replacement=0, split_replacement=0, software=9)
        software["result"]["counters"]["invalidated_lines"]["software"] = 9
        row = cm.raw_row(software)
        self.assertEqual((row["mode"], row["read_grant"], row["budget"], row["L"], row["E"],
                          row["tracking_bits"], row["budget_bits"]), ("software", "", "", "", "", 0, 0))
        rows = [cm.raw_row(fake_outcome("line", 1, 100)), row]
        entry = next(e for e in cm.summarize(rows) if e["mode"] == "software")
        # Software HANDOFF invalidations count in the total; coherence-caused 9 + 1 + 2.
        self.assertEqual(entry["invalidated_lines.total_per_1k_median"], 45)
        self.assertEqual(entry["coherence_caused_misses_per_1k_median"], 12)
        self.assertIsNone(entry["directory_demand_lookups_per_1k_ratio_to_line"])
        self.assertIsNone(entry["bypass_eligible_share_median"])  # no lookups
        self.assertIsNone(entry["owner_region_share_median"])
        self.assertEqual(entry["smallest_sufficient_budget"], "")
        self.assertIsNone(entry["peak_line_over_capacity_median"])
        summary = cm.summarize(rows)
        markdown = cm.summary_markdown("demo", "cmd", rows, summary, [], 0.05, ["random-tiny"])
        self.assertIn("| - | - | software | - / - | 0 |", markdown)
        self.assertIn("No software column for random-tiny", markdown)
        self.assertIn("HANDOFF invalidations 9", markdown)
        # Software over line at line's (exclusive, full): data misses 0 / 0 is blank, then
        # coherence-caused 12 / 13 and invalidated 45 / 36.
        self.assertIn(f"| exclusive | full |  | {cm.fmt(12 / 13)} | {cm.fmt(45 / 36)} |", markdown)
        self.assertIn("| line grant | line budget | data misses only |", markdown)
        self.assertIn("Software has no permission misses", markdown)


class UncachedModesTest(unittest.TestCase):
    """The untracked-accelerator compare modes (docs/metrics.md, Untracked accelerator counters)."""

    def runs(self, base=DEFAULT):
        experiment = ExpansionTest.experiment(
            self, workloads=["handoff-tiny", "random-tiny"],
            modes=["line", "region", "dual", "line_uncached", "region_uncached", "dual_uncached",
                   "line_self_invalidate", "region_self_invalidate", "dual_self_invalidate", "software_uncached"])
        return cm.expand(experiment, base)

    def test_base_mode_tables_with_uncached(self):
        runs = self.runs()
        # random-tiny has no handoffs, so only line, region and dual run on it.
        self.assertEqual({r["mode"] for r in runs if r["workload"] == "random-tiny"}, {"line", "region", "dual"})
        by_id = {r["run_id"]: r for r in runs}
        accel_runs = [r for r in runs if r["mode"] in cm.ACCEL_MODES]
        self.assertEqual(len(accel_runs), 6 * 2 * 2 * 2)  # modes, budgets, grants, seeds of handoff-tiny
        for run in accel_runs:
            base_mode = cm.ACCEL_MODES[run["mode"]]
            tracked = by_id[run["run_id"].removesuffix(run["mode"]) + base_mode]
            value = "uncached" if run["mode"] in cm.UNCACHED_MODES else "self_invalidate"
            self.assertEqual(run["config"], dict(tracked["config"], accel_coherence=value))
            self.assertEqual(run["budget_bits"], tracked["budget_bits"])
            self.assertEqual(tracked["config"]["accel_coherence"], "tracked")
        software = [r for r in runs if r["mode"] == "software_uncached"]
        self.assertEqual(len(software), 2)  # one per seed of handoff-tiny
        for run in software:
            self.assertEqual(run["config"], dict(DEFAULT, mode="software", seed=run["seed"],
                                                 accel_coherence="uncached"))
            self.assertEqual((run["budget"], run["read_grant"]), ("", ""))
        with self.assertRaisesRegex(ValueError, "need an accelerator"):
            self.runs(dict(DEFAULT, cpu_agents=2, agent_count=2))

    def test_tracked_cache_lines(self):
        # Every agent's cache with tracked accelerators, the CPUs' alone otherwise, none without a directory.
        line = fake_outcome("line", 1, 100)
        uncached = fake_outcome("line", 1, 100)
        uncached["run"]["mode"] = "line_uncached"
        uncached["result"]["configuration"]["accel_coherence"] = "uncached"
        software = fake_outcome("software", 1, 0, budget="", grant="")
        rows = [cm.raw_row(o) for o in (line, uncached, software)]
        self.assertEqual([r["tracked_cache_lines"] for r in rows], [16, 8, 0])
        summary = {e["mode"]: e for e in cm.summarize(rows)}
        self.assertEqual(summary["line_uncached"]["tracked_cache_lines"], 8)
        markdown = cm.summary_markdown("demo", "cmd", rows, list(summary.values()), [], 0.05, [])
        self.assertIn("The `_uncached` modes give the accelerators no cache", markdown)
        self.assertNotIn("The `_self_invalidate` modes", markdown)
        self_invalidate = fake_outcome("line", 1, 100)
        self_invalidate["run"]["mode"] = "line_self_invalidate"
        self_invalidate["result"]["configuration"]["accel_coherence"] = "self_invalidate"
        row = cm.raw_row(self_invalidate)
        self.assertEqual(row["tracked_cache_lines"], 8)
        markdown = cm.summary_markdown("demo", "cmd", [row], cm.summarize([row]), [], 0.05, [])
        self.assertIn("The `_self_invalidate` modes give the accelerators write-through", markdown)


class MixedModesTest(unittest.TestCase):
    """The tracked-and-untracked accelerator compare modes (decision 0023 row 11 and test 11)."""

    BASE = dict(DEFAULT, agent_count=4, cpu_agents=2)  # two accelerators: one tracked, one untracked

    def experiment(self, **override):
        return ExpansionTest.experiment(
            self, workloads=["handoff-tiny", "random-tiny"], tracked_accel_agents=1,
            modes=["line", "region", "dual", "line_uncached", "line_mixed", "region_mixed", "dual_mixed",
                   "software", "software_uncached", "software_mixed"]) | override

    def test_base_mode_tables_with_k(self):
        runs = cm.expand(self.experiment(), self.BASE)
        # random-tiny has no handoffs, so only line, region and dual run on it.
        self.assertEqual({r["mode"] for r in runs if r["workload"] == "random-tiny"}, {"line", "region", "dual"})
        by_id = {r["run_id"]: r for r in runs}
        mixed = [r for r in runs if r["mode"] in cm.MIXED_MODES]
        self.assertEqual(len(mixed), 3 * 2 * 2 * 2)  # modes, budgets, grants, seeds of handoff-tiny
        for run in mixed:
            tracked = by_id[run["run_id"].removesuffix(run["mode"]) + cm.MIXED_MODES[run["mode"]]]
            self.assertEqual(run["config"], dict(tracked["config"], accel_coherence="uncached", tracked_accel_agents=1))
            self.assertEqual(run["budget_bits"], tracked["budget_bits"])
            self.assertEqual(cm.tracking_bits(run["config"]), cm.tracking_bits(tracked["config"]))
            # The CPUs' caches and the one tracked accelerator's.
            self.assertEqual(cm.tracked_cache_lines(run["config"]), 2 * 8 + 1 * self.BASE["accel_cache_lines"])
        self.assertTrue(all(r["config"]["tracked_accel_agents"] == 0 for r in runs
                            if r["mode"] not in (*cm.MIXED_MODES, cm.SOFTWARE_MIXED)))
        software = {r["mode"]: r for r in runs if r["mode"].startswith("software") and r["seed"] == 1}
        self.assertEqual(software["software_mixed"]["config"],
                         dict(self.BASE, mode="software", seed=1, accel_coherence="uncached", tracked_accel_agents=1))
        self.assertEqual(software["software_uncached"]["config"]["tracked_accel_agents"], 0)
        self.assertEqual(len([r for r in runs if r["mode"] == "software_mixed"]), 2)  # one per seed of handoff-tiny
        # With region_sizes line_mixed runs once, like line, and software_mixed has a blank R.
        sized = cm.expand(self.experiment(region_sizes=[4, 8]), self.BASE)
        self.assertEqual({r["region_lines"] for r in sized if r["mode"] in ("line_mixed", "software_mixed")}, {""})
        self.assertEqual({r["region_lines"] for r in sized if r["mode"] == "region_mixed"}, {4, 8})

    def test_rejected_experiments(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-mixed-test-"))
        self.addCleanup(shutil.rmtree, directory)
        path = directory / "experiment.yml"
        without_key = self.experiment()
        del without_key["tracked_accel_agents"]
        cases = {"need tracked_accel_agents, a positive integer": [without_key, self.experiment(tracked_accel_agents=0),
                                                                   self.experiment(tracked_accel_agents="1")],
                 "tracked_accel_agents needs a _mixed mode": [self.experiment(modes=["line", "line_uncached"])],
                 "cxl_traffic is rejected with the untracked": [
                     self.experiment(cxl_traffic=True, modes=["line", "line_mixed"])]}
        for message, experiments in cases.items():
            for experiment in experiments:
                with self.subTest(message):
                    path.write_text(cm.yaml.safe_dump(experiment))
                    with self.assertRaisesRegex(ValueError, message):
                        cm.load_experiment(path)
        path.write_text(cm.yaml.safe_dump(self.experiment()))
        self.assertEqual(cm.load_experiment(path)["tracked_accel_agents"], 1)
        # K must leave an untracked accelerator of the base config: an input error before any run.
        for base, k in ((self.BASE, 2), (DEFAULT, 1), (dict(self.BASE, cpu_agents=4), 1)):
            with self.subTest(k=k, cpu_agents=base["cpu_agents"]):
                with self.assertRaisesRegex(ValueError, "must be at least 1 and below"):
                    cm.expand(self.experiment(tracked_accel_agents=k, modes=["line", "line_mixed"]), base)

    def test_rows_summary_and_label(self):
        outcomes = []
        for mode, config_mode in (("line", "line"), ("line_uncached", "line"), ("line_mixed", "line"),
                                  ("software", "software"), ("software_uncached", "software"),
                                  ("software_mixed", "software")):
            software = config_mode == "software"
            outcome = fake_outcome(config_mode, 1, 0 if software else 100,
                                   budget="" if software else "full", grant="" if software else "exclusive")
            outcome["run"]["mode"] = mode
            configuration = outcome["result"]["configuration"]
            configuration.update(self.BASE, mode=config_mode, seed=1)
            if mode != "line" and mode != "software":
                configuration["accel_coherence"] = "uncached"
            if mode.endswith("_mixed"):
                configuration["tracked_accel_agents"] = 1
            outcomes.append(outcome)
        rows = [cm.raw_row(o) for o in outcomes]
        self.assertEqual([r["tracked_accel_agents"] for r in rows], [0, 0, 1, 0, 0, 1])
        self.assertEqual([r["tracked_cache_lines"] for r in rows], [32, 16, 24, 0, 0, 0])
        summary = cm.summarize(rows)
        markdown = cm.summary_markdown("demo", "cmd", rows, summary, [], 0.05, [], mixed_agents=(1, 2))
        label = cm.MIXED_LABEL.format(k=1, x=2)
        self.assertIn("1 of 2 accelerators tracked, the first 1 by agent number", label)
        self.assertIn("The `_mixed` modes keep the first accelerators' caches tracked", markdown)
        self.assertEqual(markdown.count(label), 2)  # the paragraph and the table
        self.assertIn("`software_mixed` (non-coherent DMA beside the tracked accelerators' software caches)",
                      markdown)
        no_mixed = cm.summary_markdown("demo", "cmd", rows[:2], cm.summarize(rows[:2]), [], 0.05, [])
        self.assertNotIn("`_mixed`", no_mixed)
        # An older raw.csv without the column reads it as 0.
        self.assertTrue(cm.added_column("tracked_accel_agents"))
        self.assertEqual(cm.missing_value("tracked_accel_agents", rows[0], self.BASE), 0)


class RoleModesTest(unittest.TestCase):
    """Region entries for accelerators only (decision 0024, Tests item 12)."""

    HEADLINE = cm.read_flat_config(ROOT / "configs/workloads/workloads-headline.yml")

    def experiment(self, **override):
        return {"workloads": ["handoff-tiny"], "seeds": [1], "modes": ["line", "dual", "dual_pool", "dual_role",
                                                                      "dual_pool_role", "broadcast", "software"],
                "read_grants": ["exclusive"], "budgets": {"full": 1, "half": 0.5}, "region_sizes": [4, 8],
                "full_check_every": 1000, "base_config": "configs/default.yml"} | override

    def test_base_mode_tables_and_bits(self):
        for factor in (1, 0.25):
            line_entries = cm.budget_line_entries(self.HEADLINE, factor)
            for size in (16, 64):
                base = dict(self.HEADLINE, region_lines=size)
                for mode, base_mode in cm.ROLE_MODES.items():
                    with self.subTest(factor=factor, R=size, mode=mode):
                        bits, config = cm.budget_capacities(base, mode, line_entries)
                        base_bits, base_config = cm.budget_capacities(base, base_mode, line_entries)
                        self.assertEqual((bits, config["dual_region_owner"]), (base_bits, "accelerator"))
                        self.assertEqual(dict(config, dual_region_owner="any"), base_config)
                        self.assertEqual(cm.tracking_bits(config), cm.tracking_bits(base_config))
        # Every other mode runs with any, whatever the base config says.
        base = dict(DEFAULT, dual_region_owner="accelerator")
        for mode in ("line", "region", "dual", "dual_pool", "dual_fewest_lines", "dual_uncached", cm.SECTORED):
            self.assertEqual(cm.budget_capacities(base, mode, 16)[1]["dual_region_owner"], "any", mode)
        self.assertNotIn("dual_role", cm.REGIONLESS + cm.VARIANT_MODES)

    def test_expansion(self):
        base = dict(DEFAULT, dual_region_owner="accelerator")
        runs = cm.expand(self.experiment(), base)
        owners = {(r["mode"], r.get("region_lines", "")): r["config"]["dual_region_owner"]
                  for r in runs if r["budget"] in ("full", "")}
        # The role modes run once per R, beside dual and dual_pool; broadcast and software run with any.
        self.assertEqual(owners, {("line", ""): "any", ("dual", 4): "any", ("dual", 8): "any",
                                  ("dual_pool", 4): "any", ("dual_pool", 8): "any",
                                  ("dual_role", 4): "accelerator", ("dual_role", 8): "accelerator",
                                  ("dual_pool_role", 4): "accelerator", ("dual_pool_role", 8): "accelerator",
                                  ("broadcast", ""): "any", ("software", ""): "any"})
        self.assertIn("dual_region_owner: accelerator",
                      cm.flat_config_text(next(r for r in runs if r["mode"] == "dual_role")))

    def test_input_errors_before_any_run(self):
        with self.assertRaisesRegex(ValueError, "dual_role, dual_pool_role need an accelerator"):
            cm.expand(self.experiment(), dict(DEFAULT, cpu_agents=2))
        self.assertTrue(cm.expand(self.experiment(modes=["line", "dual"]), dict(DEFAULT, cpu_agents=2)))
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "experiment.yml"
            path.write_text(cm.yaml.safe_dump(self.experiment(modes=["line", "dual", "dual_role"], cxl_traffic=True)))
            with self.assertRaisesRegex(ValueError, "cxl_traffic is rejected with dual_role"):
                cm.load_experiment(path)
            path.write_text(cm.yaml.safe_dump(self.experiment(modes=["line", "dual", "dual_role"])))
            self.assertEqual(cm.load_experiment(path)["modes"], ["line", "dual", "dual_role"])

    def rows(self):
        """Fake runs of the base and role modes at headline x1, R = 16 and 64."""
        rows = []
        for size in (16, 64):
            for mode in ("dual", "dual_pool", "dual_role", "dual_pool_role"):
                _, config = cm.budget_capacities(dict(self.HEADLINE, region_lines=size), mode, 32768)
                outcome = fake_outcome("dual", 1, 100, budget="x1")
                outcome["run"].update(mode=mode, region_lines=size)
                outcome["result"]["configuration"] = dict(config, read_grant="exclusive", seed=1)
                model_only = outcome["result"]["model_only_counters"]
                model_only["line_entry_allocations"] = 30
                model_only["split_owner_transfers_by_role"]["cpu"]["accelerator_owner"] = 2
                cpu = model_only["demand_by_role"]["cpu"]
                cpu.update(read_ops=200, write_ops=50)
                cpu["data_miss_causes"]["directory_replacement"] = 5
                rows.append(cm.raw_row(outcome))
        return rows

    def test_summary(self):
        rows = self.rows()
        self.assertEqual([r["dual_region_owner"] for r in rows[:4]], ["any", "any", "accelerator", "accelerator"])
        self.assertEqual(rows[0]["splits_by_role.accelerator.cpu_owner"], 0)
        summary = cm.summarize(rows)
        role = next(e for e in summary if e["mode"] == "dual_role")
        # 1,000 READ and WRITE records; 30 line entries, none by a split.
        self.assertEqual(role["split_owner_transfers_by_role.cpu.accelerator_owner_per_1k_median"], 2)
        self.assertEqual(role["line_entry_allocations_not_split_per_1k_median"], 30)
        self.assertEqual(role["accelerator_back_invalidations.cpu_per_1k_median"], 0)
        # The CPUs' replaced-entry misses per 1,000 of all records, beside the per-CPU-record column.
        self.assertEqual(role["cpu_directory_replacement_misses_per_1k_median"], 5)
        self.assertEqual(role["cpu_split_replacement_misses_per_1k_median"], 0)
        self.assertEqual(role["demand_by_role.cpu.data_miss_causes.directory_replacement_per_1k_median"], 20)
        capacities = cm.role_capacities(self.HEADLINE, {"x1": 1}, [16, 64], ["dual_role", "dual_pool_role"])
        markdown = cm.summary_markdown("demo", "cmd", rows, summary, [], 0.05, [], capacities=capacities)
        # The label verbatim from docs/metrics.md, once before the results and once with the table.
        metrics = " ".join((ROOT / "docs/metrics.md").read_text(encoding="utf-8").split())
        self.assertIn(f'Every such table carries: "{cm.ROLE_LABEL}"', metrics)
        self.assertEqual(markdown.count(cm.ROLE_LABEL), 2)
        self.assertEqual(markdown.count("Read grant: exclusive."), 2)
        # The capacity table from the configs: short where L or P is below 4 x 4,096 CPU lines.
        self.assertLess(markdown.index("| dual, dual_role | x1 | 16 |"), markdown.index("## w"))
        for line in ("| dual, dual_role | x1 | 16 | 15072 / 11408 | 16384 | short |",
                     "| dual, dual_role | x1 | 64 | 15072 / 4704 | 16384 | short |",
                     "| dual_pool, dual_pool_role | x1 | 16 | P 22832 (33-bit slots) | 16384 |  |",
                     "| dual_pool, dual_pool_role | x1 | 64 | P 9408 (80-bit slots) | 16384 | short |"):
            self.assertIn(line, markdown.splitlines())
        for head in ("region entries (cpu / accelerator owner)", "transfers by cpu (cpu / accelerator owner)",
                     "line allocations without a split", "CPU dir.-repl. misses", "CPU split-repl. misses",
                     "accelerator back-invalidations (by cpu / accelerator)"):
            self.assertIn(head, markdown)
        # Each role row follows its base mode at the same budget and R.
        role_table = markdown.split("Region entries for accelerators only, each role mode")[1].split("\n\n")[1]
        heads = role_table.splitlines()[0].split(" | ")
        self.assertEqual(role_table.splitlines()[2].split(" | ")[heads.index("CPU dir.-repl. misses")], "5")
        self.assertEqual([line.split(" | ")[2:4] for line in role_table.splitlines()[2:]],
                         [[size, mode] for size in ("16", "64")
                          for mode in ("dual", "dual_role", "dual_pool", "dual_pool_role")])
        plain = cm.summary_markdown("demo", "cmd", rows[:2], cm.summarize(rows[:2]), [], 0.05, [])
        self.assertNotIn(cm.ROLE_LABEL, plain)

    def test_older_runs(self):
        # A raw.csv saved before the field and the counters reads the field as any and the
        # counters blank, and a group with such a run gets none of their cells.
        self.assertEqual(cm.missing_value("dual_region_owner", {"mode": "dual"}, DEFAULT), "any")
        for column in cm.OWNER_ROLE_COUNTERS:
            self.assertTrue(cm.added_column(column))
            self.assertEqual(cm.missing_value(column, {"mode": "dual"}, DEFAULT), "")
        self.assertEqual(len(cm.OWNER_ROLE_COUNTERS), 10)
        rows = self.rows()[:2]
        old = dict(rows[0], **dict.fromkeys(cm.OWNER_ROLE_COUNTERS, ""), seed=2,
                   **{name: "" for name in rows[0] if name.startswith(cm.ROLE_PREFIX)}, line_entry_allocations="")
        summary = {e["mode"]: e for e in cm.summarize(rows + [old])}
        self.assertIsNone(summary["dual"]["split_owner_transfers_by_role.cpu.accelerator_owner_per_1k_median"])
        self.assertIsNone(summary["dual"]["cpu_directory_replacement_misses_per_1k_median"])
        self.assertEqual(summary["dual_pool"]["cpu_directory_replacement_misses_per_1k_median"], 5)
        self.assertEqual(summary["dual_pool"]["split_owner_transfers_by_role.cpu.accelerator_owner_per_1k_median"], 2)


class RangeModesTest(unittest.TestCase):
    """The range-policy compare modes (decision 0021 row 15; docs/metrics.md, Range policy counters)."""

    def experiment(self, **override):
        return ExpansionTest.experiment(
            self, workloads=["handoff-tiny", "random-tiny"], range_policies="software",
            modes=["line", "region", "dual", "line_ranges", "region_ranges", "dual_ranges", "software"]) | override

    def test_base_mode_tables_with_trace(self):
        runs = cm.expand(self.experiment(), DEFAULT)
        # random-tiny has no handoffs, so only line, region and dual run on it.
        self.assertEqual({r["mode"] for r in runs if r["workload"] == "random-tiny"}, {"line", "region", "dual"})
        by_id = {r["run_id"]: r for r in runs}
        ranges = [r for r in runs if r["mode"] in cm.RANGE_MODES]
        self.assertEqual(len(ranges), 3 * 2 * 2 * 2)  # modes, budgets, grants, seeds of handoff-tiny
        for run in ranges:
            base = by_id[run["run_id"].removesuffix(run["mode"]) + cm.RANGE_MODES[run["mode"]]]
            self.assertEqual(run["config"], dict(base["config"], range_policy="trace"))
            self.assertEqual(run["budget_bits"], base["budget_bits"])
            self.assertEqual(base["config"]["range_policy"], "none")
        self.assertTrue(all(r["config"]["range_policy"] == "none" for r in runs if r["mode"] not in cm.RANGE_MODES))

    def test_rejected_experiments(self):
        directory = Path(tempfile.mkdtemp(prefix="dgc-ranges-test-"))
        self.addCleanup(shutil.rmtree, directory)
        path = directory / "experiment.yml"
        cases = {"range_policies must be": {"range_policies": "hardware"},
                 "need range_policies software or uncached": {"range_policies": "none"},
                 "rejected with region_sizes": {"region_sizes": [4]},
                 "cxl_traffic is rejected with": {"cxl_traffic": True, "modes": ["line", "line_ranges"]}}
        for message, override in cases.items():
            with self.subTest(message):
                path.write_text(cm.yaml.safe_dump(self.experiment(**override)))
                with self.assertRaisesRegex(ValueError, message):
                    cm.load_experiment(path)
        path.write_text(cm.yaml.safe_dump(self.experiment()))
        self.assertEqual(cm.load_experiment(path)["range_policies"], "software")
        # A region that does not divide a preset's buffer_align stops the experiment before any run.
        with self.assertRaisesRegex(ValueError, "buffer_align"):
            cm.expand(self.experiment(), dict(DEFAULT, region_lines=1024))
        cm.expand(self.experiment(modes=["line", "line_ranges"]), dict(DEFAULT, region_lines=1024))

    def outcome(self, mode, seed, software_ops, hardware_ops, live=(6, 2, 0)):
        outcome = fake_outcome(cm.RANGE_MODES.get(mode, mode), seed, 100)
        if mode in cm.RANGE_MODES:
            outcome["run"]["mode"] = mode
            outcome["run"]["run_id"] += "_ranges"
            outcome["result"]["configuration"]["range_policy"] = "trace"
        declared = outcome["result"]["model_only_counters"]["by_declared_policy"]
        for policy, ops, cached in (("hardware", hardware_ops, live[0]), ("software", software_ops, live[1]),
                                    ("uncached", 0, live[2])):
            declared[policy].update(read_ops=ops, write_ops=0, cache_data_misses=ops // 10, messages=3 * ops,
                                    cached_lines_live_sum=cached)
        return outcome

    def test_summary_marks_single_policy_cells(self):
        rows = [cm.raw_row(o) for o in (
            self.outcome("line", 1, 400, 600), self.outcome("line_ranges", 1, 400, 600),
            self.outcome("dual", 1, 1000, 0), self.outcome("dual_ranges", 1, 1000, 0),
            self.outcome("software", 1, 400, 600))]
        summary = {e["mode"]: e for e in cm.summarize(rows)}
        self.assertEqual(summary["line_ranges"]["ranges_single_policy"], "")
        self.assertEqual(summary["dual_ranges"]["ranges_single_policy"], "software")
        self.assertEqual(summary["line"]["ranges_single_policy"], "")
        # Per 1,000 of the policy's own records: 40 misses of 400 software records.
        self.assertEqual(summary["line_ranges"]["by_declared_policy.software.cache_data_misses_per_1k_median"], 100)
        self.assertEqual(summary["line_ranges"]["by_declared_policy.software.messages_per_1k_median"], 3000)
        self.assertIsNone(summary["line"]["by_declared_policy.uncached.messages_per_1k_median"])
        # Hardware plus uncached cached lines over all of them, for range-policy rows only.
        self.assertEqual(summary["line_ranges"]["tracked_line_share_median"], 6 / 8)
        self.assertIsNone(summary["line"]["tracked_line_share_median"])
        markdown = cm.summary_markdown("demo", "cmd", rows, list(summary.values()), [], 0.05, [])
        self.assertIn("dual_ranges (equal to software)", markdown)
        self.assertIn("Equal directory bits: the range map (page attributes, 2 bits for each of the N declared "
                      "pages) is not in `tracking_bits`.", markdown)
        self.assertIn("no row is read as hardware beating software", markdown)
        # The marked cell stays out of every number across workloads.
        _, aggregates = cm.decider_tables(list(summary.values()), rows, [DEFAULT_COEFFICIENTS])
        modes = {a["mode"] for a in aggregates}
        self.assertIn("line_ranges", modes)
        self.assertNotIn("dual_ranges", modes)

    def test_saved_rows_before_the_counters(self):
        # A raw.csv saved before by_declared_policy reads blank there, and its cells blank.
        row = cm.raw_row(self.outcome("line", 1, 400, 600))
        for column in [c for c in row if c.startswith(cm.POLICY_PREFIX)]:
            self.assertTrue(cm.added_column(column))
            self.assertEqual(cm.missing_value(column, row, DEFAULT), "")
            row[column] = ""
        entry = cm.summarize([row])[0]
        self.assertIsNone(entry["by_declared_policy.software.messages_per_1k_median"])


PLRU = cm.read_flat_config(ROOT / "configs/workloads/workloads-small-plru.yml")


class ModeSwitchTest(unittest.TestCase):
    """Mode switching (decision 0025 tests 10 and 11): the oracle schedule and bound, the profile
    pairing, the switched configuration, the input errors, the raw.csv and summary columns,
    and the switch modes' absence from every cell."""

    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="dgc-switch-test-"))
        self.addCleanup(shutil.rmtree, self.directory)

    def experiment(self, drop=(), **override):
        experiment = {"workloads": ["handoff-tiny"], "seeds": [1, 2],
                      "modes": ["line", "region", "dual", "switch_oracle", "switch_profiled"],
                      "read_grants": ["exclusive"], "budgets": {"full": 1}, "full_check_every": 1000,
                      "base_config": "configs/workloads/workloads-small-plru.yml", "mode_switch_window": 2,
                      "timeseries_every": 2} | override
        path = self.directory / "experiment.yml"
        path.write_text(json.dumps({k: v for k, v in experiment.items() if k not in drop}))  # JSON is YAML
        return path

    def test_oracle_schedule_and_bound(self):
        # Window 0 ties line and region: line, first. Window 1 ties region and dual, and line is
        # not tied: region. Window 3 ties all three: dual, the previous window's mode, stays.
        self.assertEqual(cm.oracle_schedule({"line": [3, 2, 2, 1], "region": [3, 1, 2, 1], "dual": [4, 1, 1, 1]}),
                         ("lrdd", 6))
        self.assertEqual(cm.oracle_schedule({"line": [1], "region": [1], "dual": [1]}), ("l", 1))
        with self.assertRaisesRegex(ValueError, "different windows"):
            cm.oracle_schedule({"line": [1, 2], "region": [1], "dual": [1]})
        self.assertEqual(cm.letter_agreement("lrdd", "lrll"), 0.5)
        self.assertEqual(cm.letter_agreement("lr", "lrrr"), 1)  # past its end the profile keeps its last letter

    def test_input_errors(self):
        self.assertEqual(cm.load_experiment(self.experiment())["mode_switch_window"], 2)
        for override, drop, message in (
                ({"modes": ["line", "region", "switch_oracle"]}, (), "need line, region and dual"),
                ({}, ("mode_switch_window",), "need mode_switch_window"),
                ({"timeseries_every": 4}, (), "timeseries_every equal to mode_switch_window"),
                ({"warmup_records": 5}, (), "warmup_records is rejected with switch_oracle"),
                ({"cxl_traffic": True}, (), "cxl_traffic is rejected"),
                ({"modes": ["line", "region", "dual"]}, (), "mode_switch_window needs switch_oracle"),
                ({"modes": ["line", "region", "dual", "switch_oracle"], "real_traces": ["a", "b"],
                  "profile_from": {"a": "b"}}, (), "profile_from needs switch_profiled"),
                ({"real_traces": ["a"], "profile_from": {"a": "c"}}, (), "profile_from must map")):
            with self.subTest(message=message), self.assertRaisesRegex(ValueError, message):
                cm.load_experiment(self.experiment(drop, **override))
        experiment = cm.load_experiment(self.experiment())
        # The fixed runs come first; switch_runs makes the switched ones from their time series.
        self.assertEqual({r["mode"] for r in cm.expand(experiment, PLRU)}, {"line", "region", "dual"})
        with self.assertRaisesRegex(ValueError, "not fully associative"):
            cm.expand(experiment, DEFAULT)

    def fixed(self, workload, seed, mode, misses):
        _, config = cm.budget_capacities(PLRU, mode, cm.budget_line_entries(PLRU, 1))
        config.update(read_grant="exclusive", seed=seed)
        run_dir = self.directory / f"{workload}.{seed}.{mode}" / "run"
        run_dir.mkdir(parents=True)
        (run_dir / "timeseries.csv").write_text(
            "window,cache_data_misses,cache_permission_misses\n"
            + "".join(f"{i},{m - m // 2},{m // 2}\n" for i, m in enumerate(misses)))
        run = {"run_id": f"{workload}.s{seed}.full.exclusive.{mode}", "workload": workload, "seed": seed,
               "mode": mode, "read_grant": "exclusive", "budget": "full", "budget_factor": 1, "budget_bits": 0,
               "config": {field: config[field] for field in cm.CONFIG_FIELDS}}
        return {"run": run, "result_path": run_dir / "result.json", "result": {}}

    def trace(self, name, base):
        path = self.directory / f"{name}.trace"
        path.write_text(f"DGTRACE 1\n0 0 WRITE {base} 8 0x{len(name)} -\n1 1 READ {base} 8 - -\n")
        return path

    def test_switch_runs_and_profiles(self):
        misses = {1: {"line": [3, 2, 2, 1], "region": [3, 1, 2, 1], "dual": [4, 1, 1, 1]},
                  2: {"line": [1, 1, 1, 1], "region": [0, 2, 2, 2], "dual": [2, 0, 2, 2]}}
        outcomes = [self.fixed("handoff-tiny", seed, mode, counts) for seed, by_mode in misses.items()
                    for mode, counts in by_mode.items()]
        traces = {("handoff-tiny", 1): {"trace": self.trace("s1", "0x0"), "manifest": {"seed": 1}},
                  ("handoff-tiny", 2): {"trace": self.trace("s2", "0x40"), "manifest": {"seed": 2}}}
        experiment = cm.load_experiment(self.experiment())
        runs, invariant = cm.switch_runs(experiment, outcomes, traces)
        self.assertEqual(invariant, [])
        by_id = {r["run_id"]: r for r in runs}
        self.assertEqual(sorted(by_id), ["handoff-tiny.s1.full.exclusive.switch_oracle",
                                         "handoff-tiny.s1.full.exclusive.switch_profiled",
                                         "handoff-tiny.s2.full.exclusive.switch_oracle",
                                         "handoff-tiny.s2.full.exclusive.switch_profiled"])
        oracle = by_id["handoff-tiny.s1.full.exclusive.switch_oracle"]
        profiled = by_id["handoff-tiny.s1.full.exclusive.switch_profiled"]
        # Seed 1's own schedule; seed 2's, rdll, is its profile, the next seed cyclically.
        self.assertEqual((oracle["mode_schedule"], oracle["oracle_bound_misses"], oracle["profile_source"]),
                         ("lrdd", 6, ""))
        self.assertEqual((profiled["mode_schedule"], profiled["profile_source"]), ("rdll", "handoff-tiny.s2"))
        self.assertEqual(by_id["handoff-tiny.s2.full.exclusive.switch_profiled"]["profile_source"], "handoff-tiny.s1")
        # The tables: line mode's L, region mode's E, dual's L and E; mode the first letter.
        tables = {o["run"]["mode"]: o["run"]["config"] for o in outcomes[:3]}
        config = oracle["config"]
        self.assertEqual((config["mode"], profiled["config"]["mode"]), ("line", "region"))
        self.assertEqual((config["directory_line_entries"], config["directory_region_entries"],
                          config["switch_dual_line_entries"], config["switch_dual_region_entries"],
                          config["mode_switch_window"]),
                         (tables["line"]["directory_line_entries"], tables["region"]["directory_region_entries"],
                          tables["dual"]["directory_line_entries"], tables["dual"]["directory_region_entries"], 2))
        self.assertEqual(oracle["tracking_bits"], max(cm.tracking_bits(c) for c in tables.values()))
        self.assertIn("mode_schedule: lrdd", cm.flat_config_text(oracle))
        # A source with the run's own records, values left out, gives no profiled run.
        same = {key: dict(trace, trace=traces[("handoff-tiny", 1)]["trace"]) for key, trace in traces.items()}
        runs, invariant = cm.switch_runs(experiment, outcomes, same)
        self.assertEqual((invariant, {r["mode"] for r in runs}), (["handoff-tiny"], {"switch_oracle"}))
        # One seed: no source.
        one = cm.load_experiment(self.experiment(seeds=[1]))
        self.assertEqual({r["mode"] for r in cm.switch_runs(one, outcomes[:3], traces)[0]}, {"switch_oracle"})
        # A real trace takes the trace profile_from maps it to; one without a source has none.
        real = cm.load_experiment(self.experiment(("seeds",), workloads=[], real_traces=["a", "b"],
                                                  profile_from={"a": "b"}))
        renamed = [dict(o, run=dict(o["run"], workload=name, seed=seed)) for name, seed in (("a", 7), ("b", 9))
                   for o in outcomes if o["run"]["seed"] == (1 if name == "a" else 2)]
        real_traces = {("a", 7): {"trace": traces[("handoff-tiny", 1)]["trace"], "manifest": {"seed": 7}},
                       ("b", 9): {"trace": traces[("handoff-tiny", 2)]["trace"], "manifest": {"seed": 9}}}
        runs = {(r["workload"], r["mode"]): r for r in cm.switch_runs(real, renamed, real_traces)[0]}
        self.assertEqual(sorted(runs), [("a", "switch_oracle"), ("a", "switch_profiled"), ("b", "switch_oracle")])
        self.assertEqual((runs[("a", "switch_profiled")]["profile_source"],
                          runs[("a", "switch_profiled")]["mode_schedule"]), ("b", "rdll"))

    def switched_outcome(self, mode, seed, data_misses, schedule, bound, source=""):
        outcome = fake_outcome(mode, seed, 100)
        config = dict(outcome["result"]["configuration"], mode="line", mode_switch_window=2, mode_schedule=schedule,
                      switch_dual_line_entries=8, switch_dual_region_entries=2)
        outcome["result"]["configuration"] = config
        outcome["result"]["counters"]["cache_data_misses"] = data_misses
        outcome["result"]["model_only_counters"]["mode_switch"]["switches"] = 3
        outcome["result"]["model_only_counters"]["mode_switch"]["traffic_by_link"]["directory_to_cache"][
            "messages"] = 4
        outcome["run"].update(tracking_bits=999, mode_schedule=schedule, profile_source=source,
                              oracle_bound_misses=bound)
        return outcome

    def test_rows_summary_and_cells(self):
        outcomes = []
        for seed, oracle in ((1, 25), (2, 40)):
            for mode, data in (("line", 10), ("region", 20), ("dual", 30)):
                outcome = fake_outcome(mode, seed, 100)
                outcome["result"]["counters"]["cache_data_misses"] = data
                outcomes.append(outcome)
            outcomes.append(self.switched_outcome("switch_oracle", seed, oracle - 5, "lrll", 12))
            outcomes.append(self.switched_outcome("switch_profiled", seed, 25, "lrdd", 12, f"w.s{3 - seed}"))
        rows = [cm.raw_row(o) for o in outcomes]
        oracle_row = next(r for r in rows if r["mode"] == "switch_oracle")
        self.assertEqual({c: oracle_row[c] for c in cm.SWITCH_COLUMNS},
                         {"mode_schedule": "lrll", "profile_source": "", "oracle_bound_misses": 12,
                          "switch_dual_line_entries": 8, "switch_dual_region_entries": 2})
        self.assertEqual((oracle_row["L"], oracle_row["E"], oracle_row["tracking_bits"]),
                         (DEFAULT["directory_line_entries"], DEFAULT["directory_region_entries"], 999))
        self.assertEqual({rows[0][c] for c in cm.SWITCH_COLUMNS}, {""})
        summary = cm.summarize(rows)
        keyed = {e["mode"]: e for e in summary}
        for mode in cm.SWITCH_MODES:
            entry = keyed[mode]
            self.assertEqual((entry["directory_entries"], entry["entries_per_cached_line"],
                              entry["smallest_sufficient_budget"], entry["conflict_free_budget"]),
                             (None, None, "", ""))
            self.assertTrue(all(entry[f"{name}_median"] is None for name in cm.OCCUPANCY_RATIOS + cm.PEAKS[:2]))
        self.assertEqual(keyed["line"]["directory_entries"], DEFAULT["directory_line_entries"])
        settings = cm.latency_estimate.sweep_settings(cm.latency_estimate.load_coefficients(
            cm.latency_estimate.COEFFICIENTS_FILE))
        by_cell, aggregates = cm.decider_tables(summary, rows, settings)
        self.assertFalse({r["mode"] for r in by_cell} & set(cm.SWITCH_MODES))
        self.assertFalse({r["best_other_mode"] for r in by_cell} & set(cm.SWITCH_MODES))
        self.assertFalse({r["mode"] for r in aggregates} & set(cm.SWITCH_MODES))
        markdown = cm.summary_markdown("switch", "cmd", rows, summary, [], 0.05, [], switch_profiled=True)
        section = markdown[markdown.index("### Mode switching"):]
        for label in cm.SWITCH_LABELS:
            self.assertIn(label, section)
        # Seed 1: best single mode line, 15 misses; bound 12, switch_oracle 25, switch_profiled 30.
        # Seed 2: switch_oracle 40. Ratios per seed, then median [min, max].
        self.assertIn("| oracle bound | 12 | 0.8 [0.8, 0.8] |", section)
        self.assertIn("| `switch_oracle` | 32.5 | 2.16667 [1.66667, 2.66667] | 3 |", section)
        self.assertIn("| 0.5 | w.s2, w.s1 |", section)  # lrdd against the run's own lrll
        before = markdown[:markdown.index("### Mode switching")]
        self.assertNotIn("switch_oracle", before.split("## w", 1)[1])
        self.assertNotIn("switch_profiled", before.split("## w", 1)[1])

    def test_modeled_cycles_without_recall(self):
        # Test 11, workloads/tests/README.md (Modeled cycles without the recall): switch-dirty-v1 on
        # switch-dirty.yml, 930 cycles in all and 744 without the recall's 7 messages, 128 payload
        # bytes and one memory write.
        links = {"cache_to_directory": (11, 64), "directory_to_cache": (10, 256), "cache_to_cache": (0, 0),
                 "directory_to_memory": (5, 64), "memory_to_directory": (5, 256)}
        recall = {"cache_to_directory": (3, 64), "directory_to_cache": (2, 0), "directory_to_memory": (1, 64),
                  "memory_to_directory": (1, 0)}
        row = {"mode": "switch_oracle", "read_ops": 3, "write_ops": 1, "cache_read_hits": 0, "cache_write_hits": 0,
               "directory_demand_lookups": 4, "directory_release_lookups": 0, "memory_line_reads": 4,
               "memory_line_writes": 1, "mode_switch.dirty_writeback_lines": 1}
        for link, (messages, payload) in links.items():
            row |= {f"traffic_by_link.{link}.messages": messages, f"traffic_by_link.{link}.payload_bytes": payload}
            got = recall.get(link, (0, 0))
            row |= {f"mode_switch.traffic_by_link.{link}.messages": got[0],
                    f"mode_switch.traffic_by_link.{link}.payload_bytes": got[1]}
        settings = [DEFAULT_COEFFICIENTS]
        self.assertEqual(cm.latency_estimate.row_estimate(row, settings)["modeled_cycles"], 930)
        self.assertEqual(cm.latency_estimate.row_estimate(cm.without_recall(row), settings)["modeled_cycles"], 744)
        self.assertEqual(cm.latency_estimate.row_estimate(cm.without_recall(row), settings)["per_op"], [186])
        # With no switch the two totals are equal.
        still = {k: 0 if k.startswith("mode_switch.") else v for k, v in row.items()}
        self.assertEqual(cm.without_recall(still), still)


class SmallestSufficientTest(unittest.TestCase):
    def sweep(self, misses, mode="line", grant="exclusive"):
        return [{"workload": "w", "synthetic": True, "mode": mode, "read_grant": grant, "budget": f"x{factor}",
                 "budget_factor": factor, "seeds": 1, "coherence_caused_misses_per_1k_median": value}
                for factor, value in misses.items()]

    def smallest(self, misses, threshold=0.05):
        entries = self.sweep(misses)[::-1]  # input order does not matter
        cm.mark_smallest_sufficient(entries, threshold)
        self.assertEqual(len({e["smallest_sufficient_budget"] for e in entries}), 1)
        return entries[0]["smallest_sufficient_budget"]

    def test_within_threshold_of_the_largest_budget(self):
        self.assertEqual(self.smallest({2: 100, 1: 104, 0.5: 105, 0.25: 106}), "x0.5")  # limit 105
        self.assertEqual(self.smallest({2: 100, 1: 100, 0.5: 100}), "x0.5")
        self.assertEqual(self.smallest({2: 100, 1: 120}), "x2")
        self.assertEqual(self.smallest({2: 100, 1: 120}, threshold=0.25), "x1")

    def test_every_larger_budget_must_be_sufficient(self):
        # 0.25 is within 5% again, but 0.5 is not, so 1 is the answer.
        self.assertEqual(self.smallest({2: 100, 1: 104, 0.5: 110, 0.25: 104}), "x1")

    def test_a_smaller_budget_with_fewer_misses_passes(self):
        self.assertEqual(self.smallest({2: 100, 1: 50, 0.5: 104}), "x0.5")

    def test_missing_or_short_budget_is_no_answer(self):
        budgets = {"x2": 2, "x1": 1, "x0.5": 0.5}
        cases = (({2: 100, 1: 100}, None, "x0.5 missing"),  # every x0.5 run failed
                 ({1: 100, 0.5: 100}, None, "x2 missing"),  # the largest budget too
                 ({2: 100, 1: 100, 0.5: 100}, 1, "x1: 2 of 3 seeds"))
        for misses, short, note in cases:
            with self.subTest(note=note):
                entries = self.sweep(misses)
                for entry in entries:
                    entry["seeds"] = 2 if entry["budget_factor"] == short else 3
                cm.mark_smallest_sufficient(entries, 0.05, budgets, 3)
                self.assertEqual({(e["smallest_sufficient_budget"], e["smallest_sufficient_incomplete"])
                                  for e in entries}, {("", note)})
        # Without the experiment's budgets and seeds, each sweep's own budgets and the most
        # seeds of any entry are expected.
        entries = self.sweep({2: 100, 1: 100}) + self.sweep({2: 100}, mode="region")
        entries[0]["seeds"] = 2
        cm.mark_smallest_sufficient(entries, 0.05)
        self.assertEqual([(e["smallest_sufficient_budget"], e["smallest_sufficient_incomplete"])
                          for e in entries], [("", "x1: 1 of 2 seeds")] * 2 + [("", "x2: 1 of 2 seeds")])

    def test_a_real_trace_needs_one_run_per_budget(self):
        # The experiment has 3 seeds, but a real trace runs once.
        entries = self.sweep({2: 100, 1: 104, 0.5: 200})
        for entry in entries:
            entry["synthetic"] = False
        cm.mark_smallest_sufficient(entries, 0.05, {"x2": 2, "x1": 1, "x0.5": 0.5}, 3)
        self.assertEqual({(e["smallest_sufficient_budget"], e["smallest_sufficient_incomplete"]) for e in entries},
                         {("x1", "")})

    def test_zero_reference_and_zero_threshold(self):
        self.assertEqual(self.smallest({2: 0, 1: 0, 0.5: 0.5}), "x1")
        self.assertEqual(self.smallest({2: 10, 1: 10, 0.5: 10.5}, threshold=0), "x1")

    def test_sweeps_are_per_mode_and_grant(self):
        entries = (self.sweep({2: 10, 1: 30}) + self.sweep({2: 10, 1: 10}, mode="region")
                   + self.sweep({2: 10, 1: 10}, grant="shared")
                   + [{"workload": "w", "synthetic": True, "mode": "software", "read_grant": "", "budget": "",
                       "budget_factor": "", "coherence_caused_misses_per_1k_median": 1}])
        cm.mark_smallest_sufficient(entries, 0.05)
        self.assertEqual([e["smallest_sufficient_budget"] for e in entries],
                         ["x2", "x2", "x1", "x1", "x1", "x1", ""])


class SummaryColumnsTest(unittest.TestCase):
    def setUp(self):
        outcomes = [fake_outcome("line", 1, 100), fake_outcome("region", 1, 50)]
        half = fake_outcome("line", 1, 100, budget="half")
        half["run"]["budget_factor"] = 0.5
        half["result"]["model_only_counters"] = model_only_counters(directory_replacement=40)
        self.rows = [cm.raw_row(o) for o in outcomes + [half]]
        self.summary = cm.summarize(self.rows)

    def test_raw_row_has_the_model_only_counters(self):
        row = self.rows[0]
        self.assertEqual((row["data_miss_causes.cold"], row["permission_miss_causes.collateral_downgrade"],
                          row["bypass_eligible_lookups"], row["budget_factor"]), (10, 2, 20, 1))
        self.assertEqual(row["owner_region_lookups"], 30)

    def test_new_and_old_summary_columns(self):
        line = next(e for e in self.summary if e["mode"] == "line" and e["budget"] == "full")
        # 1,000 operations per run, so per-1k values equal counts.
        self.assertEqual(line["coherence_caused_misses_per_1k_median"], 13)
        self.assertEqual(line["data_miss_causes.cache_replacement_per_1k_median"], 5)
        self.assertEqual(line["permission_miss_causes.shared_grant_per_1k_median"], 2)
        self.assertEqual(line["bypass_eligible_lookups_per_1k_median"], 20)
        self.assertEqual(line["bypass_eligible_share_median"], 0.2)
        self.assertEqual(line["owner_region_lookups_per_1k_median"], 30)
        self.assertEqual(line["owner_region_share_median"], 0.3)
        self.assertEqual(line["handoff_ops_per_1k_median"], 7)
        # The half budget has 49 coherence-caused misses, more than 5% over 13.
        self.assertEqual({e["smallest_sufficient_budget"] for e in self.summary if e["mode"] == "line"},
                         {"full"})
        region = next(e for e in self.summary if e["mode"] == "region")
        self.assertEqual(region["smallest_sufficient_budget"], "full")
        for column in ("directory_demand_lookups_per_1k_median", "invalidated_lines.total_per_1k_ratio_to_line",
                       "peak_line_over_capacity_max", "tracking_bits_ratio_to_line", "seeds"):
            self.assertIn(column, line)

    def test_markdown_tables(self):
        markdown = cm.summary_markdown("demo", "cmd", self.rows, self.summary, [], 0.05, [])
        for expected in ("coherence-caused misses | bypass-eligible (upper bound) | owner-region (dual) |",
                         "Smallest sufficient budget",
                         "| exclusive | full (13; full: 13) | full (13; full: 13 vs line 13) |",
                         "Miss causes:", "| data: cold |", "| perm.: collateral downgrade |",
                         "within 5% of the mode's largest budget"):
            self.assertIn(expected, markdown)
        self.assertNotIn("Software", markdown)

    def test_sharer_causes_are_coherence_caused(self):
        outcome = fake_outcome("region", 1, 50)
        causes = outcome["result"]["model_only_counters"]["permission_miss_causes"]
        causes.update(sharer_present=3, region_sharer=4)
        entry = cm.summarize([cm.raw_row(outcome)])[0]
        self.assertEqual(entry["coherence_caused_misses_per_1k_median"], 13 + 3 + 4)
        self.assertEqual(entry["permission_miss_causes.region_sharer_per_1k_median"], 4)

    def test_markdown_marks_a_missing_budget(self):
        # The experiment has a half budget, but only line mode ran it.
        summary = cm.summarize(self.rows, 0.05, {"full": 1, "half": 0.5}, 1)
        markdown = cm.summary_markdown("demo", "cmd", self.rows, summary, [], 0.05, [])
        self.assertIn("| exclusive | full (13; full: 13) | no answer (half missing) |", markdown)
        region = next(e for e in summary if e["mode"] == "region")
        self.assertEqual((region["smallest_sufficient_budget"], region["smallest_sufficient_incomplete"]),
                         ("", "half missing"))

    def test_no_line_comparison_when_line_has_no_answer(self):
        # Only line mode ran half, so line lacks quarter and region lacks both.
        summary = cm.summarize(self.rows, 0.05, {"full": 1, "half": 0.5, "quarter": 0.25}, 1)
        markdown = cm.summary_markdown("demo", "cmd", self.rows, summary, [], 0.05, [])
        self.assertIn("| exclusive | no answer (quarter missing) | no answer (half missing; quarter missing) |",
                      markdown)
        self.assertNotIn("vs line", markdown)


GOLDEN_TRACE = ROOT / "workloads/real/golden.trace"


def write_real_trace(root, name="gemm_pipeline-scalesim", **manifest):
    """A real trace directory: the hand-written golden trace and a manifest made for DEFAULT."""
    directory = root / name
    directory.mkdir(parents=True)
    shutil.copyfile(GOLDEN_TRACE, directory / "trace")
    fields = {"synthetic": False, "pattern": "gemm_pipeline_scalesim", "seed": 5,
              "geometry": {"line_bytes": 64, "memory_bytes": 65536}, "agents": {"agent_count": 2, "cpu_agents": 1},
              "buffers": [{"base": 64, "bytes": 4096}],
              "trace": {"sha256": cm.hashlib.sha256(GOLDEN_TRACE.read_bytes()).hexdigest()},
              "trace_statistics": STATS} | manifest
    (directory / "manifest.json").write_text(cm.json.dumps({k: v for k, v in fields.items() if v is not None}))
    return directory


def real_outcome(mode, lookups, workload="r", pattern="gemm_pipeline_scalesim", budget="full"):
    outcome = fake_outcome(mode, 5, lookups, workload=workload, budget=budget)
    outcome["trace"] = {"manifest": {"synthetic": False, "pattern": pattern, "trace": {"sha256": "ef"},
                                     "trace_statistics": STATS}}
    return outcome


class RealTraceTest(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="dgc-compare-test-"))
        self.addCleanup(shutil.rmtree, self.root)

    def experiment(self, **override):
        return ExpansionTest.experiment(self, **{"workloads": [], "real_traces": ["gemm_pipeline-scalesim"],
                                                 "modes": ["line", "region", "dual", "software"],
                                                 "read_grants": ["exclusive"]} | override)

    def test_runs_once_per_mode_and_budget(self):
        write_real_trace(self.root)
        real = cm.load_real_traces(["gemm_pipeline-scalesim"], self.root, DEFAULT)
        runs = cm.expand(self.experiment(), DEFAULT, real)
        # 2 budgets x 3 directory modes and one software run, all under the manifest's seed 5,
        # whatever the experiment's seeds [1, 2] say.
        self.assertEqual(len(runs), 2 * 3 + 1)
        self.assertEqual({(r["workload"], r["seed"], r["config"]["seed"]) for r in runs},
                         {("gemm_pipeline-scalesim", 5, 5)})
        self.assertEqual(runs[-1]["run_id"], "gemm_pipeline-scalesim.s5.software")
        self.assertEqual(real["gemm_pipeline-scalesim"]["manifest"]["pattern"], "gemm_pipeline_scalesim")

    def test_mixed_experiment(self):
        write_real_trace(self.root)
        real = cm.load_real_traces(["gemm_pipeline-scalesim"], self.root, DEFAULT)
        runs = cm.expand(self.experiment(workloads=["handoff-tiny", "random-tiny"]), DEFAULT, real)
        counts = {w: len([r for r in runs if r["workload"] == w]) for w in dict.fromkeys(r["workload"] for r in runs)}
        # Synthetic: 2 seeds x 6 hardware runs, plus software for handoff only; the real trace last.
        self.assertEqual(counts, {"handoff-tiny": 14, "random-tiny": 12, "gemm_pipeline-scalesim": 7})

    def test_fails_before_any_run(self):
        cases = (("missing", {}, "make real-trace REAL_SCALESIM=1"),
                 ("synthetic", {"synthetic": True}, "synthetic: false"),
                 ("no synthetic field", {"synthetic": None}, "synthetic: false"),
                 ("line size", {"geometry": {"line_bytes": 32, "memory_bytes": 65536}}, "line_bytes 32"),
                 ("agents", {"agents": {"agent_count": 3, "cpu_agents": 1}}, "agent_count 3"),
                 ("cpus", {"agents": {"agent_count": 2, "cpu_agents": 2}}, "cpu_agents 2"),
                 ("memory", {"buffers": [{"base": 64, "bytes": 65536}]}, "beyond the base config's memory_bytes"),
                 ("hash", {"trace": {"sha256": "00"}}, "SHA-256"))
        for index, (name, manifest, message) in enumerate(cases):
            with self.subTest(name):
                root = self.root / str(index)
                if name != "missing":
                    write_real_trace(root, **manifest)
                with self.assertRaisesRegex(ValueError, message):
                    cm.load_real_traces(["gemm_pipeline-scalesim"], root, DEFAULT)
        (self.root / "0/gemm_pipeline-scalesim").mkdir(parents=True)  # no manifest.json
        with self.assertRaisesRegex(ValueError, "make llama-trace"):
            cm.load_real_traces(["gemm_pipeline-scalesim"], self.root / "0", DEFAULT)

    def test_missing_trace_stops_main_before_the_work_directory_goes(self):
        # In a child, so this process keeps its CPUs and priority.
        path = self.root / "real-only.yml"
        path.write_text("base_config: configs/default.yml\nreal_traces: [nope]\nseeds: [1]\nmodes: [line]\n"
                        "read_grants: [exclusive]\nbudgets: {full: 1}\nfull_check_every: 1000\n")
        keep = self.root / "work/real-only/keep"
        keep.parent.mkdir(parents=True)
        keep.write_text("")
        result = subprocess.run(
            [sys.executable, "scripts/compare_modes.py", "--experiment", str(path), "--binary", "x",
             "--build-info", "x", "--work-root", str(self.root / "work"), "--real-trace-root", str(self.root)],
            cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn("real trace nope", result.stderr)
        self.assertTrue(keep.is_file())

    def test_experiment_keys(self):
        good = ("base_config: configs/default.yml\nseeds: [1]\nmodes: [line]\nread_grants: [exclusive]\n"
                "budgets: {full: 1}\nfull_check_every: 1000\n")
        path = self.root / "e.yml"
        path.write_text(good + "real_traces: [gemm_pipeline-scalesim]\n")
        self.assertEqual(cm.load_experiment(path)["workloads"], [])
        path.write_text(good.replace("seeds: [1]\n", "") + "real_traces: [gemm_pipeline-scalesim]\n")
        self.assertEqual(cm.load_experiment(path)["seeds"], [])  # seeds is optional without workloads
        path.write_text(good.replace("seeds: [1]", "seeds: []") + "real_traces: [gemm_pipeline-scalesim]\n")
        with self.assertRaises(ValueError):  # but a seeds key that is present must be valid
            cm.load_experiment(path)
        for name, extra in (("neither", ""),("empty lists", "workloads: []\nreal_traces: []\n"),
                            ("a path", "real_traces: [a/b]\n"), ("dot dot", "real_traces: ['..']\n"),
                            ("twice", "workloads: [handoff-tiny]\nreal_traces: [handoff-tiny]\n")):
            with self.subTest(name):
                path.write_text(good + extra)
                with self.assertRaises(ValueError):
                    cm.load_experiment(path)
        # The committed file: x2 to x0.5, every mode once per budget, plus software, per trace.
        experiment = cm.load_experiment(ROOT / "configs/experiments/real-traces.yml")
        base = cm.read_flat_config(ROOT / experiment["base_config"])
        fake = {name: {"manifest": {"seed": 0}} for name in experiment["real_traces"]}
        self.assertEqual(len(cm.expand(experiment, base, fake)), 2 * (3 * 11 + 1))

    def test_rows_labels_and_outputs(self):
        outcomes = ([fake_outcome(mode, seed, 100) for seed in (1, 2, 3) for mode in ("line", "region")]
                    + [real_outcome(mode, 100) for mode in ("line", "region")]
                    + [real_outcome("line", 100, workload="k", pattern="gemm_pipeline")])
        row = cm.raw_row(outcomes[-3])
        self.assertEqual((row["synthetic"], row["pattern"], row["preset_sha256"], row["seed"]),
                         (False, "gemm_pipeline_scalesim", "", 5))
        self.assertEqual(list(row), list(cm.raw_row(outcomes[0])))  # one set of raw.csv columns
        directory = self.root / "out"
        build_info = self.root / "build.json"
        build_info.write_text("{}")
        experiment = cm.OPTIONAL_EXPERIMENT_KEYS | {
            "base_config": "configs/default.yml",
            "workloads": ["w"], "real_traces": ["r", "k"], "seeds": [1, 2, 3], "modes": ["line", "region"],
            "read_grants": ["exclusive"], "budgets": {"full": 1}, "full_check_every": 1000}
        args = type("Args", (), {"build_info": str(build_info), "original_binary": "model_runner", "jobs": 1})()
        cm.write_results(directory, ROOT / "configs/experiments/mode-compare-tiny.yml", experiment, outcomes,
                         "cmd", args, {"started": "now", "wall": 1})
        with open(directory / "raw.csv", newline="") as handle:
            raw = list(csv.DictReader(handle))
        self.assertEqual([r["synthetic"] for r in raw], ["True"] * 6 + ["False"] * 3)
        with open(directory / "summary.csv", newline="") as handle:
            summary = {(r["workload"], r["mode"]): r for r in csv.DictReader(handle)}
        real = summary["r", "line"]
        self.assertEqual((real["synthetic"], real["seeds"], real["smallest_sufficient_budget"],
                          real["smallest_sufficient_incomplete"]), ("False", "1", "full", ""))
        self.assertEqual(summary["w", "line"]["synthetic"], "True")
        details = cm.json.loads((directory / "run-details.json").read_text())
        self.assertEqual(details["synthetic"], {"w": True, "r": False, "k": False})
        markdown = (directory / "summary.md").read_text()
        self.assertNotIn("Synthetic workloads,", markdown)
        self.assertIn("synthetic workloads (w: generated traces", markdown)
        self.assertIn("real-program traces (r, k: one run per configuration", markdown)
        sections = dict(zip(("w", "r", "k"), markdown.split("\n## ")[1:]))
        self.assertIn("Trace statistics (median over seeds,", sections["w"])
        self.assertNotIn("Real trace", sections["w"])
        for name, accelerator in (("r", "SCALE-Sim's modeled DRAM traffic for the same GEMMs"),
                                  ("k", "the CPU running the kernel (not accelerator dataflow)")):
            label = sections[name].split("\n\n")[1]
            self.assertTrue(label.startswith("Real trace (`synthetic: false`): the CPU program `gemm_pipeline` "
                                             "traced with Valgrind Lackey"), label)
            for words in (accelerator, "seed 5", "declared buffers", "cold start included"):
                self.assertIn(words, label)
            self.assertIn("Trace statistics (4-line regions)", sections[name])

    def test_synthetic_opening_unchanged(self):
        rows = [cm.raw_row(fake_outcome("line", 1, 100))]
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        self.assertIn("\n\nSynthetic workloads, model only (`backend: model`); not application executions. "
                      "Counts are per 1,000 READ+WRITE records, median over seeds. Tracking bits", markdown)


class IntervalTest(unittest.TestCase):
    def rows(self, lookups_by_seed, workload="w", pattern="p"):
        rows = []
        for seed, coherence in lookups_by_seed.items():
            outcome = fake_outcome("line", seed, 100, workload=workload)
            outcome["result"]["model_only_counters"] = model_only_counters(coherence=coherence)
            outcome["trace"]["manifest"] = dict(outcome["trace"]["manifest"], pattern=pattern)
            rows.append(cm.raw_row(outcome))
        return rows

    def test_bootstrap_interval_of_the_median(self):
        values = [1, 2, 3, 4, 50]
        low, high = cm.median_interval(values)
        self.assertEqual((low, high), cm.median_interval(list(values)))  # a fixed RNG seed
        self.assertLessEqual(low, 3)
        self.assertGreaterEqual(high, 3)
        self.assertTrue(1 <= low <= high <= 50)
        self.assertEqual(cm.median_interval([7, 7, 7]), (None, None))
        self.assertEqual(cm.median_interval([7]), (None, None))

    def test_summary_columns_and_cells(self):
        # Coherence-caused misses are the fake run's 13 with its 3 data coherence misses
        # replaced: 10 + coherence, so 10, 20 and 30.
        entry = cm.summarize(self.rows({1: 0, 2: 10, 3: 20}))[0]
        self.assertEqual(entry["coherence_caused_misses_per_1k_median"], 20)
        low, high = entry["coherence_caused_misses_per_1k_ci95_low"], entry["coherence_caused_misses_per_1k_ci95_high"]
        self.assertEqual((low, high), cm.median_interval([10, 20, 30]))
        self.assertEqual(entry["cache_misses.total_per_1k_median"], 5)  # 0 data + 5 permission
        self.assertIsNone(entry["cache_misses.total_per_1k_ci95_low"])  # the same every seed
        self.assertEqual(entry["pattern"], "p")
        rows = self.rows({1: 0, 2: 10, 3: 20})
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        self.assertIn(f"| 5 | 20 [{cm.fmt(low)}, {cm.fmt(high)}] |", markdown)

    def test_adversarial_workloads_have_their_own_section(self):
        rows = self.rows({1: 0}, workload="evil", pattern="adversarial") + self.rows({1: 0}, workload="w")
        markdown = cm.summary_markdown("demo", "cmd", rows, cm.summarize(rows), [], 0.05, [])
        self.assertLess(markdown.index("## w\n"), markdown.index("## Adversarial workloads"))
        self.assertLess(markdown.index("## Adversarial workloads"), markdown.index("### evil\n"))
        self.assertNotIn("Adversarial", cm.summary_markdown("demo", "cmd", rows[1:], cm.summarize(rows[1:]),
                                                            [], 0.05, []))


def prior_row(mode, seed=1, budget="x1", factor=1, grant="exclusive", misses=20, cold=5, lookups=100, release=0,
              evictions=0, workload="w", pattern="p", **fields):
    """A raw.csv row with 1,000 READ and WRITE records, so per-1,000 values are the counts: `misses`
    data misses, `cold` of them cold, and no permission misses. A region buffer run is a region
    configuration."""
    outcome = fake_outcome("region" if mode == "region_buffer" else mode, seed, lookups, workload=workload,
                           grant=grant, budget=budget)
    outcome["trace"]["manifest"] = dict(outcome["trace"]["manifest"], pattern=pattern)
    row = cm.raw_row(outcome)
    row.update({"mode": mode, "budget_factor": factor, "cache_data_misses": misses, "cache_permission_misses": 0,
                "data_miss_causes.cold": cold, "directory_release_lookups": release,
                "line_directory_evictions": evictions}, **fields)
    return row


class PriorWorkColumnsTest(unittest.TestCase):
    """The comparison-summary columns that line results up with prior work (docs/metrics.md)."""

    def summary(self, rows, **kwargs):
        return {(e["mode"], e["read_grant"], e["budget"], e.get("region_lines", "")): e
                for e in cm.summarize(rows, base=DEFAULT, **kwargs)}

    def test_derived_counts_and_storage(self):
        rows = [prior_row("line", lookups=100, release=40), prior_row("region", lookups=50, release=10, misses=30),
                prior_row("dual"), prior_row("software", budget="", grant="", factor="")]
        summary = self.summary(rows)
        line, region = summary[("line", "exclusive", "x1", "")], summary[("region", "exclusive", "x1", "")]
        self.assertEqual((line["directory_lookups.total_per_1k_median"], line["cache_misses.non_cold_per_1k_median"]),
                         (140, 15))
        self.assertEqual(region["cache_misses.non_cold_per_1k_ratio_to_line"], 25 / 15)
        self.assertEqual(region["directory_lookups.total_per_1k_ratio_to_line"], 60 / 140)
        # L = 16, E = 4, L + E = 20, none in software; 16 cached lines of 64 bytes.
        self.assertEqual([summary[k]["directory_entries"] for k in summary], [16, 4, 20, 0])
        self.assertEqual((line["entries_per_cached_line"], line["tracking_kib"], line["tracking_percent_of_cache_data"]),
                         (1, 496 / 8192, 100 * 496 / (16 * 64 * 8)))
        self.assertEqual(summary[("software", "", "", "")]["tracking_percent_of_cache_data"], 0)
        # Without the base configuration the two cached-line columns are blank.
        self.assertIsNone(cm.summarize(rows)[0]["entries_per_cached_line"])
        # Lookups removed, from the medians, against line and region mode in the same cell.
        self.assertEqual((region["lookups_removed_vs_line_demand"], region["lookups_removed_vs_line_demand_release"]),
                         (0.5, 1 - 60 / 140))
        self.assertEqual(region["lookups_removed_vs_region_demand"], 0)
        dual = summary[("dual", "exclusive", "x1", "")]
        self.assertEqual(dual["lookups_removed_vs_region_demand"], 1 - 100 / 50)
        self.assertIsNone(summary[("software", "", "", "")]["lookups_removed_vs_line_demand"])
        self.assertIsNone(cm.summarize(rows[:1])[0]["lookups_removed_vs_region_demand"])  # no region run

    def test_conflict_free_reference(self):
        # Line mode evicts at x0.5 in one seed, at no larger budget: x1 is the reference.
        rows = [prior_row("line", seed, budget, factor, misses=misses, evictions=evictions)
                for seed in (1, 2)
                for budget, factor, misses, evictions in (("x0.5", 0.5, 40, 3 if seed == 1 else 0),
                                                         ("x1", 1, 20, 0), ("x2", 2, 10, 0))]
        rows += [prior_row("region", seed, "x0.5", 0.5, misses=30) for seed in (1, 2)]
        rows += [prior_row("software", seed, "", "", grant="", misses=50) for seed in (1, 2)]
        summary = self.summary(rows)
        region = summary[("region", "exclusive", "x0.5", "")]
        self.assertEqual(region["conflict_free_budget"], "x1")
        self.assertEqual(region["cache_misses.total_per_1k_ratio_to_conflict_free_line"], 30 / 20)
        self.assertEqual(region["cache_misses.non_cold_per_1k_ratio_to_conflict_free_line"], 25 / 15)
        software = summary[("software", "", "", "")]
        self.assertEqual(software["conflict_free_budget"], "")  # no grant; summary.md gives it per grant
        markdown = cm.summary_markdown("demo", "cmd", rows, list(summary.values()), [], 0.05, [])
        self.assertIn("exclusive: x1 (misses 20, non-cold 15 per 1,000 records); software over it 2.5, non-cold 3",
                      markdown)
        # A line eviction at x1 leaves x2; one at x2, the largest, leaves none.
        rows[1]["line_directory_evictions"] = 1
        self.assertEqual(self.summary(rows)[("region", "exclusive", "x0.5", "")]["conflict_free_budget"], "x2")
        rows[2]["line_directory_evictions"] = 1
        summary = self.summary(rows)
        self.assertIsNone(summary[("region", "exclusive", "x0.5", "")]["cache_misses.total_per_1k_ratio_to_conflict_free_line"])
        self.assertIn("exclusive: no budget qualifies", cm.summary_markdown("demo", "cmd", rows, list(summary.values()),
                                                                            [], 0.05, []))

    def test_paired_intervals(self):
        # Per-seed ratios 30/10, 30/20 and 30/30 against line; their median's interval, not the
        # ratio of medians' (30 / 20).
        rows = [prior_row("line", seed, misses=10 * seed, cold=0) for seed in (1, 2, 3)]
        rows += [prior_row("region", seed, misses=30, cold=0) for seed in (1, 2, 3)]
        region = self.summary(rows)[("region", "exclusive", "x1", "")]
        expected = cm.median_interval([3, 1.5, 1])
        self.assertEqual((region["cache_misses.total_per_1k_ratio_to_line_ci95_low"],
                          region["cache_misses.total_per_1k_ratio_to_line_ci95_high"]), expected)
        self.assertEqual((region["cache_misses.non_cold_per_1k_ratio_to_conflict_free_line_ci95_low"],
                          region["cache_misses.non_cold_per_1k_ratio_to_conflict_free_line_ci95_high"]), expected)
        # None where a reference seed counts 0, or one seed is all there is.
        rows[0]["cache_data_misses"] = 0
        self.assertIsNone(self.summary(rows)[("region", "exclusive", "x1", "")][
            "cache_misses.total_per_1k_ratio_to_line_ci95_low"])
        self.assertIsNone(self.summary(rows[1:2] + rows[4:5])[("region", "exclusive", "x1", "")][
            "cache_misses.total_per_1k_ratio_to_line_ci95_low"])

    def test_modeled_cycles_and_busy_share(self):
        # COUNTERS at the base coefficients: 100 lookups * 10, 30 messages * 10, 200 payload
        # bytes * 0.125, 50 reads and 20 writes * 100, no hits: 8325 cycles.
        rows = [prior_row("line"), prior_row("region", lookups=50),
                prior_row("software", budget="", grant="", factor="", lookups=0)]
        summary = self.summary(rows)
        line, region = summary[("line", "exclusive", "x1", "")], summary[("region", "exclusive", "x1", "")]
        self.assertEqual(line["modeled_cycles_per_op_median"], 8.325)
        self.assertEqual(line["directory_busy_share_median"], 1000 / 8325)
        self.assertAlmostEqual(region["modeled_cycles_per_op_ratio_to_line"], 7825 / 8325)
        self.assertLess(line["modeled_cycles_per_op_sweep_min"], 8.325)
        self.assertGreater(line["directory_busy_share_sweep_max"], 1000 / 8325)
        software = summary[("software", "", "", "")]
        self.assertEqual((software["directory_busy_share_median"], software["directory_busy_share_sweep_max"]), (0, 0))
        # Software pays C: 7 handoffs * 100.
        self.assertEqual(software["modeled_cycles_per_op_median"], (8325 - 1000 + 700) / 1000)
        self.assertIn("latency-coefficients.yml", cm.summary_markdown("demo", "cmd", rows, list(summary.values()),
                                                                      [], 0.05, []))

    def test_oracle_shares(self):
        rows = [prior_row("line", seed, oracle_line_private_misses=10, oracle_region_private_misses=5 * seed)
                for seed in (1, 2)]
        line = cm.summarize(rows)[0]
        self.assertEqual((line["oracle_line_private_misses_per_1k_median"], line["oracle_line_private_share_median"]),
                         (10, 0.5))
        self.assertEqual((line["oracle_region_private_share_min"], line["oracle_region_private_share_max"]),
                         (0.25, 0.5))
        # A run from before the counters leaves every cell computed from them blank.
        old = dict(rows[1])
        for name in cm.BLANK_IF_MISSING:
            del old[name]
        for line in (cm.summarize([old])[0], cm.summarize([rows[0], dict(old, **dict.fromkeys(cm.BLANK_IF_MISSING, ""))])[0]):
            self.assertIsNone(line["oracle_line_private_share_median"])
            self.assertIsNone(line["oracle_region_private_misses_per_1k_median"])
            self.assertIsNone(line["oracle_line_private_misses_per_1k_ratio_to_line"])

    def test_occupancy_allocation_and_role_columns(self):
        # 1,007 measured records (600 READ, 400 WRITE, 7 HANDOFF); line mode has L = 16, region E = 4.
        line = prior_row("line", evictions=10, line_entries_live_sum=8 * 1007, cached_lines_live_sum=16 * 1007,
                         cached_regions_live_sum=4 * 1007, line_entry_allocations=40,
                         **{"directory_victims_empty.line": 2,
                            "demand_by_role.cpu.read_ops": 300, "demand_by_role.cpu.write_ops": 200,
                            "demand_by_role.cpu.cache_data_misses": 5,
                            "demand_by_role.accelerator.read_ops": 300, "demand_by_role.accelerator.write_ops": 200,
                            "demand_by_role.accelerator.cache_data_misses": 15,
                            "demand_by_role.accelerator.cache_permission_misses": 5})
        region = prior_row("region", region_entries_live_sum=2 * 1007, region_entry_allocations=10,
                           **{"directory_victims_empty.region": 1, "region_victim_cached_lines.zero": 1,
                              "region_victim_cached_lines.one": 2, "region_victim_cached_lines.two": 1,
                              "region_victim_cached_lines.three_or_more": 1,
                              "demand_by_role.cpu.read_ops": 500, "demand_by_role.cpu.cache_data_misses": 10})
        dual = prior_row("dual", line_entries_live_sum=1007, region_entries_live_sum=3 * 1007)
        line_row = line
        summary = self.summary([line, region, dual])
        line, region = summary[("line", "exclusive", "x1", "")], summary[("region", "exclusive", "x1", "")]
        dual = summary[("dual", "exclusive", "x1", "")]
        self.assertEqual((line["line_table_average_occupancy_median"], line["live_entries_per_cached_line_median"],
                          line["region_density_median"], line["line_invalidation_rate_median"]), (0.5, 0.5, 4, 0.2))
        self.assertIsNone(line["region_table_average_occupancy_median"])
        self.assertIsNone(line["region_entry_share_median"])  # only dual has both entry types
        self.assertIsNone(line["region_victim_cached_lines.zero_share_median"])  # no region victim
        self.assertEqual(line["line_entry_allocations_per_1k_median"], 40)
        self.assertEqual(region["region_table_average_occupancy_median"], 0.5)
        self.assertEqual(region["region_invalidation_rate_median"], (5 - 1) / 10)  # 5 region evictions
        self.assertEqual([region[f"region_victim_cached_lines.{b}_share_median"] for b in cm.VICTIM_BUCKETS],
                         [0.2, 0.4, 0.2, 0.2])
        self.assertEqual(dual["region_entry_share_median"], 0.75)
        # Per 1,000 of each role's own READ and WRITE records.
        self.assertEqual(line["demand_by_role.cpu.cache_data_misses_per_1k_median"], 10)
        self.assertEqual(line["demand_by_role.accelerator.cache_misses.total_per_1k_median"], 40)
        self.assertEqual(region["demand_by_role.cpu.cache_data_misses_per_1k_ratio_to_line"], 2)
        self.assertIsNone(region["demand_by_role.accelerator.cache_data_misses_per_1k_median"])  # no records
        # A run from before the counters leaves every cell computed from them blank.
        old = {k: v for k, v in prior_row("line").items()
               if k not in cm.OCCUPANCY_COUNTERS and not k.startswith(cm.ROLE_PREFIX)}
        old_line = self.summary([old])[("line", "exclusive", "x1", "")]
        # So does a group mixing such a run (seed 2) with a newer one (seed 1).
        mixed = dict(line_row, **dict.fromkeys(cm.OCCUPANCY_COUNTERS, ""), seed=2,
                     **{k: "" for k in line_row if k.startswith(cm.ROLE_PREFIX)})
        mixed_line = self.summary([line_row, mixed])[("line", "exclusive", "x1", "")]
        for summary_line in (old_line, mixed_line):
            for column in ("line_table_average_occupancy_median", "line_entry_allocations_per_1k_median",
                           "demand_by_role.cpu.cache_data_misses_per_1k_median", "region_density_median"):
                self.assertIsNone(summary_line[column], column)
        self.assertEqual(old_line["cache_misses.total_per_1k_median"], 20)
        self.assertEqual(mixed_line["seeds"], 2)

    def test_accelerator_link_columns(self):
        # 500 READ and WRITE records per role. The cpu role's records cross the link 10 times with
        # 640 payload bytes, the accelerator's 40 times with 1,280, all on cache_to_directory.
        def link_fields(cpu, accelerator):
            fields = {"demand_by_role.cpu.read_ops": 300, "demand_by_role.cpu.write_ops": 200,
                      "demand_by_role.accelerator.read_ops": 300, "demand_by_role.accelerator.write_ops": 200,
                      "accelerator_back_invalidations.cpu": 0, "accelerator_back_invalidations.accelerator": 0}
            for role, (messages, payload) in (("cpu", cpu), ("accelerator", accelerator)):
                for link in cm.LINKS:
                    crossed = (messages, payload) if link == "cache_to_directory" else (0, 0)
                    fields |= {f"accelerator_link.{role}.{link}.messages": crossed[0],
                               f"accelerator_link.{role}.{link}.payload_bytes": crossed[1],
                               f"accelerator_link.{role}.{link}.logical_bytes": 10 * crossed[0] + crossed[1]}
            return fields

        line_row = prior_row("line", **link_fields((10, 640), (40, 1280)))
        region_row = prior_row("region", **link_fields((20, 640), (40, 1280)))
        summary = self.summary([line_row, region_row])
        line, region = summary[("line", "exclusive", "x1", "")], summary[("region", "exclusive", "x1", "")]
        self.assertEqual((line["accelerator_link.cpu.messages.total_per_1k_median"],
                          line["accelerator_link.cpu.payload_bytes.total_per_1k_median"],
                          line["accelerator_link.accelerator.messages.total_per_1k_median"],
                          line["accelerator_link.accelerator.payload_bytes.total_per_1k_median"]), (20, 1280, 80, 2560))
        self.assertEqual(region["accelerator_link.cpu.messages.total_per_1k_ratio_to_line"], 2)
        # At k = 4 each of the 50 crossings adds 3 x 10 cycles and each payload byte 3 x 0.125, over
        # 1,000 READ and WRITE records.
        self.assertAlmostEqual(line[f"{cm.LINK_DECIDER}_median"],
                               line["modeled_cycles_per_op_median"] + (3 * 10 * 50 + 3 * 0.125 * 1920) / 1000)
        by_cell, _ = cm.decider_tables(list(summary.values()), [line_row, region_row],
                                       cm.latency_estimate.sweep_settings(cm.latency_estimate.load_coefficients(
                                           cm.latency_estimate.COEFFICIENTS_FILE)))
        row = next(r for r in by_cell if r["mode"] == "line" and r["decider"] == cm.LINK_DECIDER)
        self.assertEqual((row["median"], row["best_other_mode"], row["ratio_sweep_min"]),
                         (line[f"{cm.LINK_DECIDER}_median"], "region", None))
        # A run from before the counters, alone or beside a newer seed, leaves every link cell blank.
        old = {k: v for k, v in line_row.items() if not k.startswith(cm.LINK_PREFIXES)}
        mixed = dict(line_row, seed=2, **{k: "" for k in line_row if k.startswith(cm.LINK_PREFIXES)})
        for rows in ([old], [line_row, mixed]):
            entry = self.summary(rows)[("line", "exclusive", "x1", "")]
            for column in ("accelerator_link.cpu.messages.total_per_1k_median", f"{cm.LINK_DECIDER}_median"):
                self.assertIsNone(entry[column], column)
            self.assertIsNotNone(entry["modeled_cycles_per_op_median"])
        column = "accelerator_link.cpu.cache_to_directory.messages"
        self.assertTrue(cm.added_column(column))
        self.assertTrue(cm.added_column("accelerator_back_invalidations.cpu"))
        self.assertEqual(cm.missing_value(column, line_row, DEFAULT), "")

    def test_decider_ratio(self):
        self.assertEqual(cm.decider_ratio(3, 2), 1.5)
        self.assertEqual(cm.decider_ratio(0, 0), 1)
        self.assertIsNone(cm.decider_ratio(3, 0))
        self.assertIsNone(cm.decider_ratio(3, None))

    def test_decider_table(self):
        # Total misses: line 20, region 10, dual 30, region_buffer 8, software 40, broadcast 20.
        rows = [prior_row(mode, misses=misses) for mode, misses in
                (("line", 20), ("region", 10), ("dual", 30), ("region_buffer", 8))]
        rows += [prior_row("software", budget="", grant="", factor="", misses=40),
                 prior_row("broadcast", budget="", factor="", misses=20)]
        summary = cm.summarize(rows, base=DEFAULT)
        by_cell, aggregates = cm.decider_tables(summary, rows, cm.latency_estimate.sweep_settings(
            cm.latency_estimate.load_coefficients(cm.latency_estimate.COEFFICIENTS_FILE)))
        cell = {(r["mode"], r["decider"]): r for r in by_cell}
        self.assertEqual(len(by_cell), 6 * len(cm.DECIDERS))
        for mode, best, ratio in (("line", "region", 2), ("region", "line", 0.5), ("dual", "region", 3),
                                  ("region_buffer", "region", 0.8), ("software", "region", 4),
                                  ("broadcast", "region", 2)):
            row = cell[(mode, "cache_misses.total")]
            self.assertEqual((row["best_other_mode"], row["ratio"]), (best, ratio), mode)
            self.assertEqual((row["read_grant"], row["budget"]), ("exclusive", "x1"))
        self.assertEqual(list(cell[("line", "cache_misses.total")]),
                         ["workload", "synthetic", "mode", "read_grant", "budget", "region_lines", "decider", "median",
                          "best_other_mode", "best_other_median", "ratio", "ratio_sweep_min", "ratio_sweep_max"])
        cycles = cell[("region", "modeled_cycles_per_op")]
        self.assertLessEqual(cycles["ratio_sweep_min"], cycles["ratio"])
        self.assertGreaterEqual(cycles["ratio_sweep_max"], cycles["ratio"])
        self.assertIsNone(cell[("region", "cache_misses.total")]["ratio_sweep_min"])
        self.assertEqual(len(aggregates), len(by_cell))  # one workload, so one row each
        self.assertIn("## Deciders", cm.summary_markdown("demo", "cmd", rows, summary, [], 0.05, [], aggregates=aggregates))

    def test_line_stands_at_every_region_size(self):
        rows = [prior_row("line", region_lines="", misses=20)]
        rows += [prior_row("region", region_lines=r, misses=10 * r // 4) for r in (4, 8)]
        summary = cm.summarize(rows)
        by_cell, _ = cm.decider_tables(summary, rows, [DEFAULT_COEFFICIENTS])
        line = {r["region_lines"]: r for r in by_cell if r["mode"] == "line" and r["decider"] == "cache_misses.total"}
        self.assertEqual({r: (row["best_other_mode"], row["ratio"]) for r, row in line.items()},
                         {4: ("region", 2), 8: ("region", 1)})

    def test_decider_aggregates(self):
        # Region over line: 0.5 on a, 2 on b, 0.97 on c; the adversarial workload is left out,
        # and a real trace is its own class.
        rows = []
        for workload, pattern, ratio in (("a", "p", 0.5), ("b", "p", 2), ("c", "p", 0.97), ("evil", "adversarial", 9)):
            rows += [prior_row("line", workload=workload, pattern=pattern, misses=10),
                     prior_row("region", workload=workload, pattern=pattern, misses=10 * ratio)]
        rows += [prior_row("line", workload="r", misses=10, synthetic=False),
                 prior_row("region", workload="r", misses=0, synthetic=False)]
        _, aggregates = cm.decider_tables(cm.summarize(rows), rows, [DEFAULT_COEFFICIENTS])
        region = next(a for a in aggregates if a["mode"] == "region" and a["decider"] == "cache_misses.total"
                      and a["synthetic"])
        self.assertEqual(region["workloads"], 3)
        self.assertAlmostEqual(region["geometric_mean_ratio"], 0.97 ** (1 / 3))
        self.assertAlmostEqual(region["arithmetic_mean_ratio"], 3.47 / 3)
        self.assertAlmostEqual(region["harmonic_mean_ratio"], 3 / (2 + 0.5 + 1 / 0.97))
        self.assertEqual((region["worst_ratio"], region["worst_workload"], region["best_ratio"],
                          region["best_workload"]), (2, "b", 0.5, "a"))
        self.assertEqual((region["wins_below_1"], region["wins_below_0_95"]), (2, 1))
        real = next(a for a in aggregates if a["mode"] == "region" and a["decider"] == "cache_misses.total"
                    and not a["synthetic"])
        self.assertEqual((real["workloads"], real["arithmetic_mean_ratio"]), (1, 0))
        self.assertIsNone(real["geometric_mean_ratio"])  # a ratio of 0
        self.assertIsNone(real["harmonic_mean_ratio"])


DEFAULT_COEFFICIENTS = {name: entry["value"] for name, entry in cm.latency_estimate.load_coefficients(
    cm.latency_estimate.COEFFICIENTS_FILE).items()}


class SavedResultsTest(unittest.TestCase):
    """--summarize-from: the summaries rebuilt from saved raw.csv files."""

    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="dgc-compare-test-"))
        self.addCleanup(shutil.rmtree, self.directory)
        self.experiment_path = self.directory / "split.yml"
        self.experiment_path.write_text(
            "base_config: configs/default.yml\nworkloads: [handoff-tiny, gemm-tiny]\nseeds: [1, 2, 3]\n"
            "modes: [line, region]\nread_grants: [exclusive]\nbudgets: {full: 1, half: 0.5}\n"
            "full_check_every: 1000\n")
        build_info = self.directory / "model_runner.build.json"
        build_info.write_text("{}")
        self.args = type("Args", (), {"build_info": str(build_info), "original_binary": "model_runner",
                                      "jobs": 1})()

    def outcomes(self, workload, seeds):
        outcomes = []
        for seed in seeds:
            for budget, factor in (("full", 1), ("half", 0.5)):
                for mode, lookups in (("line", 100 * seed), ("region", 50 + seed)):
                    outcome = fake_outcome(mode, seed, lookups, workload=workload, budget=budget)
                    outcome["run"]["budget_factor"] = factor
                    outcomes.append(outcome)
        return outcomes

    def run_and_save(self, name, outcomes):
        experiment = cm.load_experiment(self.experiment_path)
        cm.write_results(self.directory / name, self.experiment_path, experiment, outcomes, "cmd", self.args,
                         {"started": "2026-11-23T00:00:00+00:00", "wall": 1.0})
        return self.directory / name / "raw.csv"

    def test_summary_rebuilt_from_raw_csv_is_the_same(self):
        outcomes = self.outcomes("handoff-tiny", (1, 2, 3)) + self.outcomes("gemm-tiny", (1, 2, 3))
        outcomes[0]["result"]["counters"]["read_ops"] = 333  # a per-1,000 value that is not whole
        raw = self.run_and_save("ran/split", outcomes)  # the same experiment name as the rebuild's
        results_dir, count, invariant = cm.summarize_saved([raw], self.experiment_path, self.directory / "re", "cmd")
        self.assertEqual((results_dir, count, invariant), (self.directory / "re/split", 24, []))
        self.assert_same_raw(results_dir / "raw.csv", raw)
        for name in ("summary.csv", "summary.md"):
            self.assertEqual((results_dir / name).read_text(), (raw.parent / name).read_text(), name)

    def assert_same_raw(self, rebuilt, original):
        """A rebuilt raw.csv holds the original's cells, plus each added column the original
        lacks, filled as missing_value fills it."""
        with open(rebuilt, newline="") as a, open(original, newline="") as b:
            new, old = list(csv.DictReader(a)), list(csv.DictReader(b))
        self.assertEqual([{k: r[k] for k in old[0]} for r in new], old)
        self.assertTrue(all(cm.added_column(c) for c in set(new[0]) - set(old[0])))

    def test_split_seeds_merge(self):
        # handoff-tiny ran one seed and gemm-tiny all three, in two result directories,
        # listed out of the experiment's order.
        gemm = self.run_and_save("seeded", self.outcomes("gemm-tiny", (1, 2, 3)))
        handoff = self.run_and_save("fixed", self.outcomes("handoff-tiny", (1,)))
        results_dir, count, invariant = cm.summarize_saved([gemm, handoff], self.experiment_path,
                                                           self.directory / "merged", "cmd")
        self.assertEqual((count, invariant), (12 + 4, ["handoff-tiny"]))
        with open(results_dir / "summary.csv", newline="") as handle:
            summary = list(csv.DictReader(handle))
        self.assertEqual([r["workload"] for r in summary], ["handoff-tiny"] * 4 + ["gemm-tiny"] * 4)
        for row in summary:
            self.assertEqual((row["smallest_sufficient_budget"], row["smallest_sufficient_incomplete"]),
                             ("half", ""), row["workload"])
        self.assertIn("handoff-tiny choose no addresses by seed, so one seed stands for all 3",
                      (results_dir / "summary.md").read_text())
        details = cm.json.loads((results_dir / "run-details.json").read_text())
        self.assertEqual([s["raw_csv"] for s in details["summarized_from"]], [str(gemm), str(handoff)])
        # Run directly, the one-seed workload has too few seeds for an answer.
        direct = cm.summarize([cm.raw_row(o) for o in self.outcomes("handoff-tiny", (1,))],
                              budgets={"full": 1, "half": 0.5}, seeds=3)
        self.assertEqual({e["smallest_sufficient_incomplete"] for e in direct}, {"full: 1 of 3 seeds; half: 1 of 3 seeds"})

    def test_rejects_duplicates_and_strangers(self):
        raw = self.run_and_save("ran", self.outcomes("handoff-tiny", (1,)))
        with self.assertRaisesRegex(ValueError, "twice"):
            cm.summarize_saved([raw, raw], self.experiment_path, self.directory / "re", "cmd")
        stranger = self.run_and_save("w", [fake_outcome("line", 1, 100)])  # workload w
        with self.assertRaisesRegex(ValueError, "workload w is not in the experiment"):
            cm.summarize_saved([stranger], self.experiment_path, self.directory / "re", "cmd")

    def test_warmup_column(self):
        # summary.md states N; a raw.csv without the column was run with N = 0,
        # and files with different N are not one experiment.
        raw = self.run_and_save("ran", self.outcomes("handoff-tiny", (1, 2, 3)))
        self.assertIn("No warm-up: every record is counted.", (raw.parent / "summary.md").read_text())
        with open(raw, newline="") as handle:
            rows = list(csv.DictReader(handle))
        old = self.directory / "old.csv"
        with open(old, "w", newline="") as handle:
            writer = csv.DictWriter(handle, [c for c in rows[0] if c != "warmup_records"])
            writer.writeheader()
            writer.writerows([{k: v for k, v in r.items() if k != "warmup_records"} for r in rows])
        results_dir, count, _ = cm.summarize_saved([old], self.experiment_path, self.directory / "re", "cmd")
        self.assert_same_raw(results_dir / "raw.csv", raw)
        warm = self.outcomes("gemm-tiny", (1, 2, 3))
        for outcome in warm:
            outcome["result"]["warmup"]["records"] = 100
        warm_raw = self.run_and_save("warm", warm)
        self.assertIn("Warm-up: the first 100 records", (warm_raw.parent / "summary.md").read_text())
        with self.assertRaisesRegex(ValueError, "different warmup_records"):
            cm.summarize_saved([raw, warm_raw], self.experiment_path, self.directory / "mixed", "cmd")

    def test_raw_csv_from_before_the_region_fill(self):
        # A raw.csv without the fill's columns read no fill line, so it summarizes with them at 0;
        # likewise one without the probe filters' columns filtered no grant and skipped or cleared nothing.
        fill_columns = ("traffic_by_opcode.MemRead.prefetch.messages", "unused_prefetched_lines",
                        "bypass.bypass_grants_filtered", "bypass.bypass_filter_skips", "bypass.bypass_filter_clears")
        raw = self.run_and_save("ran", self.outcomes("handoff-tiny", (1, 2, 3)))
        with open(raw, newline="") as handle:
            rows = list(csv.DictReader(handle))
        old = self.directory / "old-fill.csv"
        with open(old, "w", newline="") as handle:
            writer = csv.DictWriter(handle, [c for c in rows[0] if c not in fill_columns])
            writer.writeheader()
            writer.writerows([{k: v for k, v in r.items() if k not in fill_columns} for r in rows])
        results_dir, _, _ = cm.summarize_saved([old], self.experiment_path, self.directory / "re-fill", "cmd")
        with open(results_dir / "summary.csv", newline="") as handle:
            summary = list(csv.DictReader(handle))
        self.assertTrue(summary and all(float(s["unused_prefetched_lines_per_1k_median"]) == 0 and
                                        float(s["bypass.bypass_grants_filtered_per_1k_median"]) == 0 and
                                        float(s["bypass.bypass_filter_skips_per_1k_median"]) == 0 and
                                        float(s["bypass.bypass_filter_clears_per_1k_median"]) == 0
                                        for s in summary))

    def test_raw_csv_with_and_without_added_columns(self):
        # A newer file has the oracle counters, uncached_reads and tracked_cache_lines; an older one
        # lacks them. Together, the older rows read uncached_reads 0, tracked_cache_lines the 16
        # cached lines, and blank oracle counters, which leave its oracle cells blank.
        old = self.run_and_save("old", self.outcomes("handoff-tiny", (1, 2, 3)))
        ran = self.run_and_save("ran", self.outcomes("gemm-tiny", (1, 2, 3)))
        added = {"oracle_line_private_misses": 3, "oracle_region_private_misses": 1, "uncached_reads": 2,
                 "tracked_cache_lines": 16}
        with open(ran, newline="") as handle:
            rows = list(csv.DictReader(handle))
        new = self.directory / "new.csv"
        with open(new, "w", newline="") as handle:
            writer = csv.DictWriter(handle, list(rows[0]) + list(added))
            writer.writeheader()
            writer.writerows(r | added for r in rows)
        results_dir, count, _ = cm.summarize_saved([old, new], self.experiment_path, self.directory / "re", "cmd")
        self.assertEqual(count, 24)
        with open(results_dir / "raw.csv", newline="") as handle:
            merged = {r["workload"]: r for r in csv.DictReader(handle)}
        self.assertEqual({k: merged["handoff-tiny"][k] for k in added},
                         {"oracle_line_private_misses": "", "oracle_region_private_misses": "", "uncached_reads": "0",
                          "tracked_cache_lines": "16"})
        with open(results_dir / "summary.csv", newline="") as handle:
            summary = {r["workload"]: r for r in csv.DictReader(handle)}
        self.assertEqual(summary["handoff-tiny"]["oracle_line_private_share_median"], "")
        self.assertEqual(summary["gemm-tiny"]["oracle_line_private_share_median"], "0.6")  # 3 of 5 misses
        # Any other difference in columns still stops the rebuild.
        with open(new, "w", newline="") as handle:
            writer = csv.DictWriter(handle, list(rows[0]) + ["surprise"])
            writer.writeheader()
            writer.writerows(r | {"surprise": 1} for r in rows)
        with self.assertRaisesRegex(ValueError, "surprise"):
            cm.summarize_saved([old, new], self.experiment_path, self.directory / "again", "cmd")

    def test_raw_csv_lacking_every_added_column(self):
        # One file saved before every added column, summarized alone: each reads as its off value
        # (0, or the tracked cached lines) or blank, so the summary still builds.
        ran = self.run_and_save("ran", self.outcomes("handoff-tiny", (1, 2, 3)) + self.outcomes("gemm-tiny", (1, 2, 3)))
        with open(ran, newline="") as handle:
            rows = [{k: v for k, v in r.items() if not cm.added_column(k)} for r in csv.DictReader(handle)]
        self.assertNotIn("data_miss_causes.self_invalidation", rows[0])
        old = self.directory / "old.csv"
        with open(old, "w", newline="") as handle:
            writer = csv.DictWriter(handle, list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)
        results_dir, count, _ = cm.summarize_saved([old], self.experiment_path, self.directory / "re", "cmd")
        self.assertEqual(count, 24)
        with open(results_dir / "raw.csv", newline="") as handle:
            merged = next(csv.DictReader(handle))
        self.assertEqual({k: merged[k] for k in ("uncached_reads", "data_miss_causes.self_invalidation",
                                                 "traffic_by_opcode.ReadNC.coherence.messages",
                                                 "tracked_cache_lines", "oracle_line_private_misses",
                                                 "demand_by_role.cpu.read_ops",
                                                 "accelerator_link.cpu.cache_to_directory.messages",
                                                 "dual_region_owner", "splits_by_role.accelerator.cpu_owner")},
                         {"uncached_reads": "0", "data_miss_causes.self_invalidation": "0",
                          "traffic_by_opcode.ReadNC.coherence.messages": "0", "tracked_cache_lines": "16",
                          "oracle_line_private_misses": "", "demand_by_role.cpu.read_ops": "",
                          "accelerator_link.cpu.cache_to_directory.messages": "", "dual_region_owner": "any",
                          "splits_by_role.accelerator.cpu_owner": ""})
        with open(results_dir / "summary.csv", newline="") as handle:
            self.assertEqual(next(csv.DictReader(handle))["splits_by_role.accelerator.cpu_owner_per_1k_median"], "")
        self.assertEqual(set(cm.added_columns()) - set(merged), set())

    def test_raw_csv_from_before_the_occupancy_counters(self):
        # An older file lacks the occupancy, allocation and role columns: together with a newer
        # one its rows read them blank, and its cells computed from them are blank.
        def without_counters(row):
            return {k: v for k, v in row.items()
                    if k not in cm.OCCUPANCY_COUNTERS and not k.startswith(cm.ROLE_PREFIX)}

        ran = self.run_and_save("ran", self.outcomes("handoff-tiny", (1, 2, 3)))
        with open(ran, newline="") as handle:
            rows = [without_counters(r) for r in csv.DictReader(handle)]
        old = self.directory / "old.csv"
        with open(old, "w", newline="") as handle:
            writer = csv.DictWriter(handle, list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)
        outcomes = self.outcomes("gemm-tiny", (1, 2, 3))
        for outcome in outcomes:
            outcome["result"]["model_only_counters"]["line_entry_allocations"] = 4
        new = self.run_and_save("new", outcomes)
        results_dir, count, _ = cm.summarize_saved([old, new], self.experiment_path, self.directory / "re", "cmd")
        self.assertEqual(count, 24)
        with open(results_dir / "raw.csv", newline="") as handle:
            merged = {r["workload"]: r for r in csv.DictReader(handle)}
        self.assertEqual((merged["handoff-tiny"]["line_entry_allocations"],
                          merged["handoff-tiny"]["demand_by_role.cpu.read_ops"]), ("", ""))
        self.assertEqual(merged["gemm-tiny"]["line_entry_allocations"], "4")
        with open(results_dir / "summary.csv", newline="") as handle:
            summary = {(r["workload"], r["mode"]): r for r in csv.DictReader(handle)}
        self.assertEqual(summary[("handoff-tiny", "line")]["line_entry_allocations_per_1k_median"], "")
        self.assertAlmostEqual(float(summary[("gemm-tiny", "line")]["line_entry_allocations_per_1k_median"]), 4)

    def test_run_passes_warmup_and_timeseries(self):
        calls = []
        experiment = cm.load_experiment(self.experiment_path) | {"warmup_records": 5, "timeseries_every": 10}
        work = self.directory / "work"
        (work / "configs").mkdir(parents=True)
        run = cm.expand(experiment, cm.read_flat_config(ROOT / "configs/default.yml"))[0]
        failed = type("Process", (), {"returncode": 1, "stderr": "not run"})()
        args = type("Args", (), {"binary": "b", "build_info": "i"})()
        original = cm.subprocess.run
        cm.subprocess.run = lambda argv, **kwargs: calls.append(argv) or failed
        try:
            cm.run_one(run, {"trace": "t", "manifest_path": "m"}, args, experiment, work)
        finally:
            cm.subprocess.run = original
        self.assertEqual(calls[0][-3:], ["1000", "--warmup-records=5", "--timeseries-every=10"])
        # The CXL count passes its placement only when it is the device.
        for home, tail in (("host", ["1000", "--cxl-traffic"]), ("device", ["--cxl-traffic", "--cxl-home=device"])):
            calls.clear()
            cm.subprocess.run = lambda argv, **kwargs: calls.append(argv) or failed
            try:
                cm.run_one(run, {"trace": "t", "manifest_path": "m"}, args,
                           cm.load_experiment(self.experiment_path) | {"cxl_traffic": True, "cxl_home": home}, work)
            finally:
                cm.subprocess.run = original
            self.assertEqual(calls[0][-2:], tail)

    def test_old_raw_csv_takes_the_base_region_size(self):
        raw = self.run_and_save("ran", self.outcomes("handoff-tiny", (1, 2, 3)))
        sized = self.directory / "sized.yml"
        sized.write_text(self.experiment_path.read_text() + "region_sizes: [4, 8]\n")
        results_dir, _, _ = cm.summarize_saved([raw], sized, self.directory / "re", "cmd")
        with open(results_dir / "raw.csv", newline="") as handle:
            rows = list(csv.DictReader(handle))
        self.assertEqual(list(rows[0])[10], "region_lines")
        self.assertEqual({(r["mode"], r["region_lines"]) for r in rows}, {("line", ""), ("region", "4")})
        # The other way round, a raw.csv with region_lines needs region_sizes.
        with self.assertRaisesRegex(ValueError, "no region_sizes"):
            cm.summarize_saved([results_dir / "raw.csv"], self.experiment_path, self.directory / "again", "cmd")

    def test_main_needs_no_binary(self):
        raw = self.run_and_save("ran", self.outcomes("handoff-tiny", (1, 2, 3)))
        with contextlib.redirect_stdout(io.StringIO()) as out:
            code = cm.main(["--experiment", str(self.experiment_path), "--summarize-from", str(raw),
                            "--results-root", str(self.directory / "re")])
        self.assertEqual(code, 0)
        self.assertIn("summarized 12 saved runs", out.getvalue())
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()) as stderr:
            cm.main(["--experiment", str(self.experiment_path)])
        self.assertIn("--binary and --build-info are required", stderr.getvalue())


class JobsTest(unittest.TestCase):
    def test_jobs_take_1_to_8(self):
        # parse_args rejects these before anything is read or run.
        for jobs in ("0", "9", "32"):
            with self.subTest(jobs=jobs), self.assertRaises(SystemExit) as stopped, \
                    contextlib.redirect_stderr(io.StringIO()) as stderr:
                cm.main(["--experiment", "x", "--binary", "x", "--build-info", "x", "--jobs", jobs])
            self.assertEqual(stopped.exception.code, 2)
            self.assertIn("--jobs takes 1 to 8", stderr.getvalue())

    def test_pins_like_the_regression(self):
        # In a child, so this process keeps its CPUs and priority; the experiment
        # file is missing, so it stops right after pinning.
        code = ("import os, sys; sys.path.insert(0, 'scripts'); import compare_modes\n"
                "try:\n    compare_modes.main(['--experiment', '/nonexistent.yml', '--binary', 'x', "
                "'--build-info', 'x'])\nexcept OSError:\n    pass\n"
                "print(len(os.sched_getaffinity(0)), os.nice(0))")
        result = subprocess.run([sys.executable, "-c", code], cwd=ROOT, capture_output=True, text=True,
                                check=True)
        cpus, nice = map(int, result.stdout.split())
        self.assertLessEqual(cpus, 8)
        self.assertGreaterEqual(nice, 10)


if __name__ == "__main__":
    unittest.main(verbosity=2)
