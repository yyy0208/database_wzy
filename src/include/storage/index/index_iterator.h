//===----------------------------------------------------------------------===//
//
//                         CMU-DB Project (15-445/645)
//                         ***DO NO SHARE PUBLICLY***
//
// Identification: src/include/index/index_iterator.h
//
// Copyright (c) 2018, Carnegie Mellon University Database Group
//
//===----------------------------------------------------------------------===//
/**
 * index_iterator.h
 * For range scan of b+ tree
 */
#pragma once
#include "storage/page/b_plus_tree_leaf_page.h"

namespace bustub {

#define INDEXITERATOR_TYPE IndexIterator<KeyType, ValueType, KeyComparator>

INDEX_TEMPLATE_ARGUMENTS
class IndexIterator {
 public:
  // 空迭代器（对应 End），不持有任何页面
  IndexIterator();
  // 用一个已 pin 住的叶子页构造迭代器，pin 的归属随迭代器转移
  IndexIterator(Page *page, int index, BufferPoolManager *buffer_pool_manager);
  IndexIterator(const IndexIterator &other);
  auto operator=(const IndexIterator &other) -> IndexIterator &;
  ~IndexIterator();

  /** @return true 表示迭代器已到末尾（不持有任何页面） */
  auto IsEnd() -> bool;

  /** @return 当前位置的 (key, value) 引用，引用指向被 pin 住的叶子页数据 */
  auto operator*() -> const MappingType &;

  /** 前缀 ++：前进到下一条记录；当前页走完则沿叶子链表翻到下一页 */
  auto operator++() -> IndexIterator &;

  auto operator==(const IndexIterator &itr) const -> bool;
  auto operator!=(const IndexIterator &itr) const -> bool { return !(*this == itr); }

 private:
  // 当前叶子页指针；nullptr 表示已到末尾。页面由本迭代器持有一个 pin
  Page *page_{nullptr};
  // 当前叶子页内的下标
  int index_{0};
  // 缓冲池句柄，用于翻页时 Fetch / Unpin
  BufferPoolManager *buffer_pool_manager_{nullptr};
};

}  // namespace bustub
