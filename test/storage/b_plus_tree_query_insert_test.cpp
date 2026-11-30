//===----------------------------------------------------------------------===//
//
//                         BusTub
//
// b_plus_tree_query_insert_test.cpp
//
// Identification: test/storage/b_plus_tree_query_insert_test.cpp
//
// 说明：Project 2 中“查询、插入与分裂”部分（sjw 负责部分）的功能测试。
// 覆盖：空树点查与建根、重复键处理、叶子与内部节点分裂、多层树点查、
//       并发插入、并发点查，以及插入与查询同时执行。
//
//===----------------------------------------------------------------------===//

#include <algorithm>
#include <atomic>  // NOLINT
#include <cstdint>
#include <memory>
#include <numeric>
#include <random>
#include <thread>  // NOLINT
#include <utility>
#include <vector>

#include "buffer/buffer_pool_manager_instance.h"
#include "gtest/gtest.h"
#include "storage/disk/disk_manager_memory.h"
#include "storage/index/b_plus_tree.h"
#include "test_util.h"  // NOLINT

namespace bustub {

namespace {

using BPlusTreeType = BPlusTree<GenericKey<8>, RID, GenericComparator<8>>;

auto MakeKey(int64_t value) -> GenericKey<8> {
  GenericKey<8> key;
  key.SetFromInteger(value);
  return key;
}

auto MakeRid(int64_t value) -> RID {
  RID rid;
  rid.Set(static_cast<int32_t>(value >> 32), static_cast<int32_t>(value & 0xFFFFFFFF));
  return rid;
}

}  // namespace

/*
 * 空树：IsEmpty 为 true，点查返回 false；
 * 插入第一个键后建根、IsEmpty 变 false，点查可取回 value；
 * 重复插入同一个键应返回 false，且不覆盖原有 value。
 */
TEST(BPlusTreeSjwTest, EmptyTreeAndPointQuery) {
  auto key_schema = ParseCreateStatement("a bigint");
  GenericComparator<8> comparator(key_schema.get());
  DiskManagerMemory disk_manager(4096);
  auto bpm = std::make_unique<BufferPoolManagerInstance>(10, &disk_manager);
  BPlusTreeType tree("sjw_empty_pk", bpm.get(), comparator);

  page_id_t page_id = INVALID_PAGE_ID;
  auto *header_page = bpm->NewPage(&page_id);
  ASSERT_NE(header_page, nullptr);
  ASSERT_EQ(page_id, HEADER_PAGE_ID);

  ASSERT_TRUE(tree.IsEmpty());

  std::vector<RID> rids;
  ASSERT_FALSE(tree.GetValue(MakeKey(7), &rids));
  ASSERT_TRUE(rids.empty());

  ASSERT_TRUE(tree.Insert(MakeKey(7), MakeRid(7)));
  ASSERT_FALSE(tree.IsEmpty());
  ASSERT_NE(tree.GetRootPageId(), INVALID_PAGE_ID);

  rids.clear();
  ASSERT_TRUE(tree.GetValue(MakeKey(7), &rids));
  ASSERT_EQ(rids.size(), 1U);
  ASSERT_EQ(rids[0].GetSlotNum(), 7);

  rids.clear();
  ASSERT_FALSE(tree.GetValue(MakeKey(8), &rids));

  // 唯一索引：重复键插入失败，原有映射保持不变。
  ASSERT_FALSE(tree.Insert(MakeKey(7), MakeRid(9)));
  rids.clear();
  ASSERT_TRUE(tree.GetValue(MakeKey(7), &rids));
  ASSERT_EQ(rids.size(), 1U);
  ASSERT_EQ(rids[0].GetSlotNum(), 7);

  bpm->UnpinPage(HEADER_PAGE_ID, true);
}

/*
 * 用小页面强制触发叶子分裂、内部节点分裂和多层新根创建：
 * 1000 个键随机顺序插入后逐个点查，键必须全部存在且 value 正确；
 * 重复键插入全部返回 false；不存在的键点查返回 false。
 */
TEST(BPlusTreeSjwTest, LeafAndInternalSplitMultiLevel) {
  auto key_schema = ParseCreateStatement("a bigint");
  GenericComparator<8> comparator(key_schema.get());
  DiskManagerMemory disk_manager(4096);
  auto bpm = std::make_unique<BufferPoolManagerInstance>(50, &disk_manager);
  BPlusTreeType tree("sjw_split_pk", bpm.get(), comparator, 3, 3);

  page_id_t page_id = INVALID_PAGE_ID;
  auto *header_page = bpm->NewPage(&page_id);
  ASSERT_NE(header_page, nullptr);
  ASSERT_EQ(page_id, HEADER_PAGE_ID);

  const int64_t scale = 1000;
  std::vector<int64_t> keys(scale);
  std::iota(keys.begin(), keys.end(), 0);
  std::default_random_engine rng(2026);
  std::shuffle(keys.begin(), keys.end(), rng);

  for (auto key : keys) {
    ASSERT_TRUE(tree.Insert(MakeKey(key), MakeRid(key)));
  }
  ASSERT_NE(tree.GetRootPageId(), INVALID_PAGE_ID);

  std::vector<RID> rids;
  for (auto key : keys) {
    rids.clear();
    ASSERT_TRUE(tree.GetValue(MakeKey(key), &rids));
    ASSERT_EQ(rids.size(), 1U);
    ASSERT_EQ(rids[0].GetSlotNum(), static_cast<int32_t>(key));
  }

  // 每个第 7 个键再插一次，应全部被拒绝。
  for (size_t i = 0; i < keys.size(); i += 7) {
    ASSERT_FALSE(tree.Insert(MakeKey(keys[i]), MakeRid(keys[i] + 1000)));
  }

  rids.clear();
  ASSERT_FALSE(tree.GetValue(MakeKey(-1), &rids));
  rids.clear();
  ASSERT_FALSE(tree.GetValue(MakeKey(scale), &rids));

  bpm->UnpinPage(HEADER_PAGE_ID, true);
}

/*
 * 并发插入：8 个线程各插一段互不重叠的键，全部成功后并发点查；
 * 再由 8 个线程并发重复插入同一批键，应全部返回 false。
 */
TEST(BPlusTreeSjwTest, ConcurrentInsertAndDuplicate) {
  auto key_schema = ParseCreateStatement("a bigint");
  GenericComparator<8> comparator(key_schema.get());
  DiskManagerMemory disk_manager(4096);
  auto bpm = std::make_unique<BufferPoolManagerInstance>(300, &disk_manager);
  BPlusTreeType tree("sjw_concurrent_pk", bpm.get(), comparator, 8, 8);

  page_id_t page_id = INVALID_PAGE_ID;
  auto *header_page = bpm->NewPage(&page_id);
  ASSERT_NE(header_page, nullptr);
  ASSERT_EQ(page_id, HEADER_PAGE_ID);

  const int kThreads = 8;
  const int kKeysPerThread = 300;
  const int64_t kStride = 1000;

  std::atomic<int> inserted{0};
  std::vector<std::thread> workers;
  workers.reserve(kThreads);
  for (int t = 0; t < kThreads; t++) {
    workers.emplace_back([&tree, &inserted, t]() {
      Transaction transaction(static_cast<txn_id_t>(t + 1));
      for (int i = 0; i < kKeysPerThread; i++) {
        auto key = static_cast<int64_t>(t) * kStride + i;
        if (tree.Insert(MakeKey(key), MakeRid(key), &transaction)) {
          inserted++;
        }
      }
    });
  }
  for (auto &worker : workers) {
    worker.join();
  }
  ASSERT_EQ(inserted.load(), kThreads * kKeysPerThread);

  std::vector<RID> rids;
  for (int t = 0; t < kThreads; t++) {
    for (int i = 0; i < kKeysPerThread; i++) {
      auto key = static_cast<int64_t>(t) * kStride + i;
      rids.clear();
      ASSERT_TRUE(tree.GetValue(MakeKey(key), &rids));
      ASSERT_EQ(rids.size(), 1U);
      ASSERT_EQ(rids[0].GetSlotNum(), static_cast<int32_t>(key));
    }
  }

  // 并发点查：每个线程只查自己写入的范围。
  std::atomic<int> found{0};
  workers.clear();
  for (int t = 0; t < kThreads; t++) {
    workers.emplace_back([&tree, &found, t]() {
      std::vector<RID> local_rids;
      for (int i = 0; i < kKeysPerThread; i++) {
        auto key = static_cast<int64_t>(t) * kStride + i;
        local_rids.clear();
        if (tree.GetValue(MakeKey(key), &local_rids) && local_rids.size() == 1U &&
            local_rids[0].GetSlotNum() == static_cast<uint32_t>(key)) {
          found++;
        }
      }
    });
  }
  for (auto &worker : workers) {
    worker.join();
  }
  ASSERT_EQ(found.load(), kThreads * kKeysPerThread);

  // 并发重复插入：应全部失败。
  std::atomic<int> rejected{0};
  workers.clear();
  for (int t = 0; t < kThreads; t++) {
    workers.emplace_back([&tree, &rejected, t]() {
      Transaction transaction(static_cast<txn_id_t>(t + 100));
      for (int i = 0; i < kKeysPerThread; i++) {
        auto key = static_cast<int64_t>(t) * kStride + i;
        if (!tree.Insert(MakeKey(key), MakeRid(key + 1000), &transaction)) {
          rejected++;
        }
      }
    });
  }
  for (auto &worker : workers) {
    worker.join();
  }
  ASSERT_EQ(rejected.load(), kThreads * kKeysPerThread);

  bpm->UnpinPage(HEADER_PAGE_ID, true);
}

/*
 * 读写并发：先插入一批稳定的键，然后 4 个线程持续插入新键，
 * 同时 4 个线程反复点查稳定区间，点查结果必须始终正确（不能因分裂丢键）。
 */
TEST(BPlusTreeSjwTest, ConcurrentReadWhileInsert) {
  auto key_schema = ParseCreateStatement("a bigint");
  GenericComparator<8> comparator(key_schema.get());
  DiskManagerMemory disk_manager(4096);
  auto bpm = std::make_unique<BufferPoolManagerInstance>(120, &disk_manager);
  BPlusTreeType tree("sjw_readwrite_pk", bpm.get(), comparator, 8, 8);

  page_id_t page_id = INVALID_PAGE_ID;
  auto *header_page = bpm->NewPage(&page_id);
  ASSERT_NE(header_page, nullptr);
  ASSERT_EQ(page_id, HEADER_PAGE_ID);

  const int64_t kBaseStart = 10000;
  const int64_t kBaseCount = 500;
  const int kReaders = 4;
  const int kReadsPerThread = 300;
  const int kWriters = 4;
  const int kInsertsPerThread = 300;

  for (int64_t i = 0; i < kBaseCount; i++) {
    ASSERT_TRUE(tree.Insert(MakeKey(kBaseStart + i), MakeRid(kBaseStart + i)));
  }

  std::atomic<int> bad_reads{0};
  std::atomic<int> inserted{0};
  std::vector<std::thread> workers;

  for (int t = 0; t < kWriters; t++) {
    workers.emplace_back([&tree, &inserted, t]() {
      Transaction transaction(static_cast<txn_id_t>(t + 1));
      for (int i = 0; i < kInsertsPerThread; i++) {
        auto key = static_cast<int64_t>(20000 + t) * 1000 + i;
        if (tree.Insert(MakeKey(key), MakeRid(key), &transaction)) {
          inserted++;
        }
      }
    });
  }

  for (int t = 0; t < kReaders; t++) {
    workers.emplace_back([&tree, &bad_reads, t]() {
      std::default_random_engine rng(static_cast<unsigned>(2026 + t));
      std::uniform_int_distribution<int64_t> dist(0, kBaseCount - 1);
      std::vector<RID> rids;
      for (int i = 0; i < kReadsPerThread; i++) {
        auto key = kBaseStart + dist(rng);
        rids.clear();
        if (!tree.GetValue(MakeKey(key), &rids) || rids.size() != 1U ||
            rids[0].GetSlotNum() != static_cast<uint32_t>(key)) {
          bad_reads++;
        }
      }
    });
  }

  for (auto &worker : workers) {
    worker.join();
  }
  ASSERT_EQ(bad_reads.load(), 0);
  ASSERT_EQ(inserted.load(), kWriters * kInsertsPerThread);

  std::vector<RID> rids;
  for (int64_t i = 0; i < kBaseCount; i++) {
    auto key = kBaseStart + i;
    rids.clear();
    ASSERT_TRUE(tree.GetValue(MakeKey(key), &rids));
    ASSERT_EQ(rids.size(), 1U);
  }
  for (int t = 0; t < kWriters; t++) {
    for (int i = 0; i < kInsertsPerThread; i++) {
      auto key = static_cast<int64_t>(20000 + t) * 1000 + i;
      rids.clear();
      ASSERT_TRUE(tree.GetValue(MakeKey(key), &rids));
      ASSERT_EQ(rids.size(), 1U);
      ASSERT_EQ(rids[0].GetSlotNum(), static_cast<int32_t>(key));
    }
  }

  bpm->UnpinPage(HEADER_PAGE_ID, true);
}

}  // namespace bustub
