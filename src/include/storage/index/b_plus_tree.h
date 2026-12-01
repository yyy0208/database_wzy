//===----------------------------------------------------------------------===//
//
//                         CMU-DB Project (15-445/645)
//                         ***DO NO SHARE PUBLICLY***
//
// Identification: src/include/index/b_plus_tree.h
//
// Copyright (c) 2018, Carnegie Mellon University Database Group
//
//===----------------------------------------------------------------------===//
#pragma once

#include <atomic>
#include <deque>
#include <mutex>  // NOLINT
#include <queue>
#include <string>
#include <vector>

#include "concurrency/transaction.h"
#include "storage/index/index_iterator.h"
#include "storage/page/b_plus_tree_internal_page.h"
#include "storage/page/b_plus_tree_leaf_page.h"

namespace bustub {

#define BPLUSTREE_TYPE BPlusTree<KeyType, ValueType, KeyComparator>

/**
 * Main class providing the API for the Interactive B+ Tree.
 *
 * Implementation of simple b+ tree data structure where internal pages direct
 * the search and leaf pages contain actual data.
 * (1) We only support unique key
 * (2) support insert & remove
 * (3) The structure should shrink and grow dynamically
 * (4) Implement index iterator for range scan
 */
INDEX_TEMPLATE_ARGUMENTS
class BPlusTree {
  using InternalPage = BPlusTreeInternalPage<KeyType, page_id_t, KeyComparator>;
  using LeafPage = BPlusTreeLeafPage<KeyType, ValueType, KeyComparator>;

 public:
  explicit BPlusTree(std::string name, BufferPoolManager *buffer_pool_manager, const KeyComparator &comparator,
                     int leaf_max_size = LEAF_PAGE_SIZE, int internal_max_size = INTERNAL_PAGE_SIZE);

  // Returns true if this B+ tree has no keys and values.
  auto IsEmpty() const -> bool;

  // Insert a key-value pair into this B+ tree.
  auto Insert(const KeyType &key, const ValueType &value, Transaction *transaction = nullptr) -> bool;

  // Remove a key and its value from this B+ tree.
  void Remove(const KeyType &key, Transaction *transaction = nullptr);

  // return the value associated with a given key
  auto GetValue(const KeyType &key, std::vector<ValueType> *result, Transaction *transaction = nullptr) -> bool;

  // return the page id of the root node
  auto GetRootPageId() -> page_id_t;

  // index iterator
  auto Begin() -> INDEXITERATOR_TYPE;
  auto Begin(const KeyType &key) -> INDEXITERATOR_TYPE;
  auto End() -> INDEXITERATOR_TYPE;

  // print the B+ tree
  void Print(BufferPoolManager *bpm);

  // draw the B+ tree
  void Draw(BufferPoolManager *bpm, const std::string &outf);

  // read data from file and insert one by one
  void InsertFromFile(const std::string &file_name, Transaction *transaction = nullptr);

  // read data from file and remove one by one
  void RemoveFromFile(const std::string &file_name, Transaction *transaction = nullptr);

 private:
  void UpdateRootPageId(int insert_record = 0);

  // ===== P2 查询/插入所需辅助函数（sjw） =====
  // 从根向下找到 key 所在的叶页面，返回已加读锁（RLatch）并 pin 住的页面；失败返回 nullptr
  auto FindLeafPage(const KeyType &key) -> Page *;
  // 分裂叶子页面：原页保留左半，返回新建右半页的 page_id，separator 为右半页首 key
  auto SplitLeaf(LeafPage *leaf, KeyType *separator) -> page_id_t;
  // 分裂内部页面：原页保留左半，返回新建右半页的 page_id，separator 为提升到父页的 key
  auto SplitInternal(InternalPage *node, KeyType *separator) -> page_id_t;
  // 创建新的根（原根分裂时使用），返回新根的 page_id
  auto CreateNewRoot(Page *left_page, const KeyType &separator, page_id_t right_page_id) -> page_id_t;
  // 释放单个页面上的写锁与 pin
  void ReleasePage(Page *page, Transaction *transaction);
  // 释放路径上所有页面的写锁与 pin
  void ReleasePath(std::deque<Page *> *path, Transaction *transaction);

  // ===== P2 删除/重平衡所需辅助函数（qhy） =====
  // 递归处理 level 层节点的下溢：借位 / 合并 / 根收缩
  void AdjustAfterDeletion(std::deque<Page *> *path, int level, Transaction *transaction);
  // 兄弟间重新分配：node 是下溢节点，sibling 是兄弟；node_is_left 表示 node 在左
  void Redistribute(BPlusTreePage *node, BPlusTreePage *sibling, InternalPage *parent, int slot, bool node_is_left,
                    bool is_leaf);
  // 合并节点：merge_sibling_into_node=true 表示把 sibling 合并进 node，否则把 node 合并进 sibling
  void Coalesce(BPlusTreePage *node, BPlusTreePage *sibling, InternalPage *parent, int slot,
                bool merge_sibling_into_node, bool is_leaf);
  // 修改子页面的父指针（只改元数据，不需要子页面锁）
  void UpdateChildParentId(page_id_t child_id, page_id_t parent_id);
  // 彻底释放一个被合并掉/被淘汰的页面：解锁 + unpin + DeletePage + 事务账本
  void DeleteVictimPage(Page *page, Transaction *transaction);
  // 释放删除路径上剩余页面的写锁与 pin
  void ReleaseDeletePath(std::deque<Page *> *path, Transaction *transaction);

  /* Debug Routines for FREE!! */
  void ToGraph(BPlusTreePage *page, BufferPoolManager *bpm, std::ofstream &out) const;

  void ToString(BPlusTreePage *page, BufferPoolManager *bpm) const;

  // member variable
  std::string index_name_;
  std::atomic<page_id_t> root_page_id_;
  BufferPoolManager *buffer_pool_manager_;
  KeyComparator comparator_;
  int leaf_max_size_;
  int internal_max_size_;
  // 保护“空树建根”与根 id 变更
  std::mutex root_latch_;
};

}  // namespace bustub

