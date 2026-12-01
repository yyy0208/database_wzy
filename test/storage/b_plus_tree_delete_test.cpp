//===----------------------------------------------------------------------===//
//
//                         BusTub
//
// b_plus_tree_delete_test.cpp  (qhy: P2 删除 / 借位 / 合并 / 根收缩 功能测试)
//
//===----------------------------------------------------------------------===//

#include <algorithm>
#include <cstdio>
#include <numeric>
#include <random>
#include <vector>

#include "buffer/buffer_pool_manager_instance.h"
#include "gtest/gtest.h"
#include "storage/index/b_plus_tree.h"
#include "test_util.h"  // NOLINT

namespace bustub {

namespace {

// 检查：remaining 中的 key 都能查到且值正确；removed 中的 key 都查不到
void CheckKeys(BPlusTree<GenericKey<8>, RID, GenericComparator<8>> *tree, const std::vector<int64_t> &remaining,
               const std::vector<int64_t> &removed) {
  GenericKey<8> index_key;
  std::vector<RID> rids;
  for (auto key : remaining) {
    rids.clear();
    index_key.SetFromInteger(key);
    EXPECT_TRUE(tree->GetValue(index_key, &rids));
    ASSERT_EQ(rids.size(), 1);
    EXPECT_EQ(rids[0].GetSlotNum(), static_cast<uint32_t>(key & 0xFFFFFFFF));
  }
  for (auto key : removed) {
    rids.clear();
    index_key.SetFromInteger(key);
    EXPECT_FALSE(tree->GetValue(index_key, &rids));
  }
}

}  // namespace

TEST(BPlusTreeTests, DeleteTest1) {
  auto key_schema = ParseCreateStatement("a bigint");
  GenericComparator<8> comparator(key_schema.get());

  auto *disk_manager = new DiskManager("test.db");
  BufferPoolManager *bpm = new BufferPoolManagerInstance(50, disk_manager);
  BPlusTree<GenericKey<8>, RID, GenericComparator<8>> tree("foo_pk", bpm, comparator);
  GenericKey<8> index_key;
  RID rid;
  auto *transaction = new Transaction(0);

  page_id_t page_id;
  auto header_page = bpm->NewPage(&page_id);
  (void)header_page;

  std::vector<int64_t> keys = {1, 2, 3, 4, 5};
  for (auto key : keys) {
    int64_t value = key & 0xFFFFFFFF;
    rid.Set(static_cast<int32_t>(key >> 32), value);
    index_key.SetFromInteger(key);
    tree.Insert(index_key, rid, transaction);
  }
  CheckKeys(&tree, keys, {});

  std::vector<int64_t> remove_keys = {1, 5};
  for (auto key : remove_keys) {
    index_key.SetFromInteger(key);
    tree.Remove(index_key, transaction);
  }
  CheckKeys(&tree, {2, 3, 4}, remove_keys);

  bpm->UnpinPage(HEADER_PAGE_ID, true);
  delete transaction;
  delete disk_manager;
  delete bpm;
  remove("test.db");
  remove("test.log");
}

TEST(BPlusTreeTests, DeleteTest2) {
  auto key_schema = ParseCreateStatement("a bigint");
  GenericComparator<8> comparator(key_schema.get());

  auto *disk_manager = new DiskManager("test.db");
  BufferPoolManager *bpm = new BufferPoolManagerInstance(50, disk_manager);
  BPlusTree<GenericKey<8>, RID, GenericComparator<8>> tree("foo_pk", bpm, comparator);
  GenericKey<8> index_key;
  RID rid;
  auto *transaction = new Transaction(0);

  page_id_t page_id;
  auto header_page = bpm->NewPage(&page_id);
  (void)header_page;

  std::vector<int64_t> keys = {1, 2, 3, 4, 5};
  for (auto key : keys) {
    int64_t value = key & 0xFFFFFFFF;
    rid.Set(static_cast<int32_t>(key >> 32), value);
    index_key.SetFromInteger(key);
    tree.Insert(index_key, rid, transaction);
  }

  std::vector<int64_t> remove_keys = {1, 5, 3, 4};
  for (auto key : remove_keys) {
    index_key.SetFromInteger(key);
    tree.Remove(index_key, transaction);
  }
  CheckKeys(&tree, {2}, remove_keys);

  bpm->UnpinPage(HEADER_PAGE_ID, true);
  delete transaction;
  delete disk_manager;
  delete bpm;
  remove("test.db");
  remove("test.log");
}

// 小 max_size 强制触发多层分裂 + 左右借位 + 合并
TEST(BPlusTreeTests, DeleteBorrowAndMergeTest) {
  auto key_schema = ParseCreateStatement("a bigint");
  GenericComparator<8> comparator(key_schema.get());

  auto *disk_manager = new DiskManager("test.db");
  BufferPoolManager *bpm = new BufferPoolManagerInstance(50, disk_manager);
  BPlusTree<GenericKey<8>, RID, GenericComparator<8>> tree("foo_pk", bpm, comparator, 4, 4);
  GenericKey<8> index_key;
  RID rid;
  auto *transaction = new Transaction(0);

  page_id_t page_id;
  auto header_page = bpm->NewPage(&page_id);
  (void)header_page;

  std::vector<int64_t> keys(30);
  std::iota(keys.begin(), keys.end(), 1);
  for (auto key : keys) {
    rid.Set(0, static_cast<uint32_t>(key));
    index_key.SetFromInteger(key);
    ASSERT_TRUE(tree.Insert(index_key, rid, transaction));
  }
  CheckKeys(&tree, keys, {});

  // 先从左端删（触发向右借位/与右兄弟合并），再从右端删（触发向左借位/合并进左兄弟）
  std::vector<int64_t> removed;
  for (int64_t key : {1, 2, 3, 4, 5, 6, 7, 8, 28, 29, 30, 27, 26, 25}) {
    index_key.SetFromInteger(key);
    tree.Remove(index_key, transaction);
    removed.push_back(key);
  }

  std::vector<int64_t> remaining;
  for (auto key : keys) {
    if (std::find(removed.begin(), removed.end(), key) == removed.end()) {
      remaining.push_back(key);
    }
  }
  CheckKeys(&tree, remaining, removed);

  bpm->UnpinPage(HEADER_PAGE_ID, true);
  delete transaction;
  delete disk_manager;
  delete bpm;
  remove("test.db");
  remove("test.log");
}

// 删空整棵树 -> 根收缩为 INVALID_PAGE_ID；随后重新插入仍能正常工作
TEST(BPlusTreeTests, DeleteRootShrinkAndReinsertTest) {
  auto key_schema = ParseCreateStatement("a bigint");
  GenericComparator<8> comparator(key_schema.get());

  auto *disk_manager = new DiskManager("test.db");
  BufferPoolManager *bpm = new BufferPoolManagerInstance(50, disk_manager);
  BPlusTree<GenericKey<8>, RID, GenericComparator<8>> tree("foo_pk", bpm, comparator, 4, 4);
  GenericKey<8> index_key;
  RID rid;
  auto *transaction = new Transaction(0);

  page_id_t page_id;
  auto header_page = bpm->NewPage(&page_id);
  (void)header_page;

  std::vector<int64_t> keys(40);
  std::iota(keys.begin(), keys.end(), 1);
  for (auto key : keys) {
    rid.Set(0, static_cast<uint32_t>(key));
    index_key.SetFromInteger(key);
    tree.Insert(index_key, rid, transaction);
  }

  std::mt19937 rng(42);
  std::shuffle(keys.begin(), keys.end(), rng);
  for (auto key : keys) {
    index_key.SetFromInteger(key);
    tree.Remove(index_key, transaction);
  }
  EXPECT_TRUE(tree.IsEmpty());
  EXPECT_EQ(tree.GetRootPageId(), INVALID_PAGE_ID);

  std::vector<int64_t> again(10);
  std::iota(again.begin(), again.end(), 100);
  for (auto key : again) {
    rid.Set(0, static_cast<uint32_t>(key));
    index_key.SetFromInteger(key);
    ASSERT_TRUE(tree.Insert(index_key, rid, transaction));
  }
  CheckKeys(&tree, again, keys);

  bpm->UnpinPage(HEADER_PAGE_ID, true);
  delete transaction;
  delete disk_manager;
  delete bpm;
  remove("test.db");
  remove("test.log");
}

}  // namespace bustub

