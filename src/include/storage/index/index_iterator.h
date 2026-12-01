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
  IndexIterator();
  IndexIterator(Page *page, int index, BufferPoolManager *buffer_pool_manager);
  IndexIterator(const IndexIterator &other);
  auto operator=(const IndexIterator &other) -> IndexIterator &;
  ~IndexIterator();  // NOLINT

  auto IsEnd() -> bool;

  auto operator*() -> const MappingType &;

  auto operator++() -> IndexIterator &;

  auto operator==(const IndexIterator &itr) const -> bool {
    if (page_ == nullptr || itr.page_ == nullptr) {
      return page_ == itr.page_;
    }
    return page_->GetPageId() == itr.page_->GetPageId() && index_ == itr.index_;
  }

  auto operator!=(const IndexIterator &itr) const -> bool { return !(*this == itr); }

 private:
  Page *page_{nullptr};
  int index_{0};
  BufferPoolManager *buffer_pool_manager_{nullptr};
};

}  // namespace bustub

