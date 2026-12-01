/**
 * index_iterator.cpp
 */
#include <cassert>

#include "storage/index/index_iterator.h"

namespace bustub {

INDEX_TEMPLATE_ARGUMENTS
INDEXITERATOR_TYPE::IndexIterator() = default;

INDEX_TEMPLATE_ARGUMENTS
INDEXITERATOR_TYPE::IndexIterator(Page *page, int index, BufferPoolManager *buffer_pool_manager)
    : page_(page), index_(index), buffer_pool_manager_(buffer_pool_manager) {}

INDEX_TEMPLATE_ARGUMENTS
INDEXITERATOR_TYPE::IndexIterator(const IndexIterator &other)
    : page_(nullptr), index_(other.index_), buffer_pool_manager_(other.buffer_pool_manager_) {
  if (other.page_ != nullptr && buffer_pool_manager_ != nullptr) {
    page_ = buffer_pool_manager_->FetchPage(other.page_->GetPageId());
  }
}

INDEX_TEMPLATE_ARGUMENTS
auto INDEXITERATOR_TYPE::operator=(const IndexIterator &other) -> INDEXITERATOR_TYPE & {
  if (this == &other) {
    return *this;
  }
  if (page_ != nullptr && buffer_pool_manager_ != nullptr) {
    buffer_pool_manager_->UnpinPage(page_->GetPageId(), false);
  }
  page_ = nullptr;
  index_ = other.index_;
  buffer_pool_manager_ = other.buffer_pool_manager_;
  if (other.page_ != nullptr && buffer_pool_manager_ != nullptr) {
    page_ = buffer_pool_manager_->FetchPage(other.page_->GetPageId());
  }
  return *this;
}

INDEX_TEMPLATE_ARGUMENTS
INDEXITERATOR_TYPE::~IndexIterator() {  // NOLINT
  if (page_ != nullptr && buffer_pool_manager_ != nullptr) {
    buffer_pool_manager_->UnpinPage(page_->GetPageId(), false);
    page_ = nullptr;
  }
}

INDEX_TEMPLATE_ARGUMENTS
auto INDEXITERATOR_TYPE::IsEnd() -> bool { return page_ == nullptr; }

INDEX_TEMPLATE_ARGUMENTS
auto INDEXITERATOR_TYPE::operator*() -> const MappingType & {
  auto *leaf = reinterpret_cast<BPlusTreeLeafPage<KeyType, ValueType, KeyComparator> *>(page_->GetData());
  return leaf->GetItem(index_);
}

INDEX_TEMPLATE_ARGUMENTS
auto INDEXITERATOR_TYPE::operator++() -> INDEXITERATOR_TYPE & {
  if (page_ == nullptr) {
    return *this;
  }
  auto *leaf = reinterpret_cast<BPlusTreeLeafPage<KeyType, ValueType, KeyComparator> *>(page_->GetData());
  if (index_ + 1 < leaf->GetSize()) {
    ++index_;
    return *this;
  }
  page_id_t next_id = leaf->GetNextPageId();
  buffer_pool_manager_->UnpinPage(page_->GetPageId(), false);
  page_ = nullptr;
  index_ = 0;
  if (next_id != INVALID_PAGE_ID) {
    page_ = buffer_pool_manager_->FetchPage(next_id);
  }
  return *this;
}

template class IndexIterator<GenericKey<4>, RID, GenericComparator<4>>;

template class IndexIterator<GenericKey<8>, RID, GenericComparator<8>>;

template class IndexIterator<GenericKey<16>, RID, GenericComparator<16>>;

template class IndexIterator<GenericKey<32>, RID, GenericComparator<32>>;

template class IndexIterator<GenericKey<64>, RID, GenericComparator<64>>;

}  // namespace bustub

