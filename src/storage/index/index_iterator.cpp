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
  // 拷贝时重新 Fetch 一次，让新迭代器独立持有一个 pin，避免两个迭代器共用同一个 pin 计数
  if (other.page_ != nullptr && buffer_pool_manager_ != nullptr) {
    page_ = buffer_pool_manager_->FetchPage(other.page_->GetPageId());
  }
}

INDEX_TEMPLATE_ARGUMENTS
auto INDEXITERATOR_TYPE::operator=(const IndexIterator &other) -> INDEXITERATOR_TYPE & {
  if (this == &other) {
    return *this;
  }
  // 先释放当前迭代器持有的 pin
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
auto INDEXITERATOR_TYPE::operator==(const IndexIterator &itr) const -> bool {
  // 两个都到末尾视为相等；只有一个到末尾则不等。这里直接判 page_，避免在 const 方法里调用非 const 的 IsEnd()
  const bool this_end = (page_ == nullptr);
  const bool other_end = (itr.page_ == nullptr);
  if (this_end && other_end) {
    return true;
  }
  if (this_end || other_end) {
    return false;
  }
  // 位置由叶子页号 + 页内下标唯一确定；两个迭代器可能各自 Fetch 出独立的 Page* 指针，不能比指针地址
  return page_->GetPageId() == itr.page_->GetPageId() && index_ == itr.index_;
}

INDEX_TEMPLATE_ARGUMENTS
auto INDEXITERATOR_TYPE::operator*() -> const MappingType & {
  assert(page_ != nullptr && !IsEnd());
  auto *leaf = reinterpret_cast<BPlusTreeLeafPage<KeyType, ValueType, KeyComparator> *>(page_->GetData());
  assert(index_ >= 0 && index_ < leaf->GetSize());
  return leaf->GetItem(index_);
}

INDEX_TEMPLATE_ARGUMENTS
auto INDEXITERATOR_TYPE::operator++() -> INDEXITERATOR_TYPE & {
  if (page_ == nullptr) {
    return *this;
  }
  auto *leaf = reinterpret_cast<BPlusTreeLeafPage<KeyType, ValueType, KeyComparator> *>(page_->GetData());
  // 页内还有后继，直接前进一格
  if (index_ + 1 < leaf->GetSize()) {
    ++index_;
    return *this;
  }
  // 当前页已走完：先释放旧页的 pin，再沿叶子链表翻到下一页；无后继则置为 End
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
