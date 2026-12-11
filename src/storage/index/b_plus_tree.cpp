#include <algorithm>
#include <string>

#include "common/exception.h"
#include "common/logger.h"
#include "common/rid.h"
#include "storage/index/b_plus_tree.h"
#include "storage/page/header_page.h"

namespace bustub {
INDEX_TEMPLATE_ARGUMENTS
BPLUSTREE_TYPE::BPlusTree(std::string name, BufferPoolManager *buffer_pool_manager, const KeyComparator &comparator,
                          int leaf_max_size, int internal_max_size)
    : index_name_(std::move(name)),
      root_page_id_(INVALID_PAGE_ID),
      buffer_pool_manager_(buffer_pool_manager),
      comparator_(comparator),
      leaf_max_size_(leaf_max_size),
      internal_max_size_(internal_max_size) {}

/*
 * Helper function to decide whether current b+tree is empty
 */
INDEX_TEMPLATE_ARGUMENTS
auto BPLUSTREE_TYPE::IsEmpty() const -> bool { return root_page_id_.load() == INVALID_PAGE_ID; }

/*****************************************************************************
 * SEARCH
 *****************************************************************************/
/*
 * 从根开始向下查找叶子页面。
 * 返回的页面已持有读锁并处于 pin 状态，调用方使用完毕后必须 RUnlatch + UnpinPage。
 * 采用 latch crabbing：拿到子页面读锁后立刻释放父页面读锁。
 */
INDEX_TEMPLATE_ARGUMENTS
auto BPLUSTREE_TYPE::FindLeafPage(const KeyType &key) -> Page * {
  for (;;) {
    page_id_t root_id = root_page_id_.load();
    if (root_id == INVALID_PAGE_ID) {
      return nullptr;
    }
    Page *page = buffer_pool_manager_->FetchPage(root_id);
    if (page == nullptr) {
      return nullptr;
    }
    page->RLatch();
    // 等锁期间根可能被其他线程换掉，重新来一次
    if (root_page_id_.load() != root_id) {
      page->RUnlatch();
      buffer_pool_manager_->UnpinPage(root_id, false);
      continue;
    }
    while (true) {
      auto *node = reinterpret_cast<BPlusTreePage *>(page->GetData());
      if (node->IsLeafPage()) {
        return page;
      }
      auto *internal = reinterpret_cast<InternalPage *>(node);
      int idx = internal->Lookup(key, comparator_);
      page_id_t child_id = internal->ValueAt(idx);
      Page *child_page = buffer_pool_manager_->FetchPage(child_id);
      if (child_page == nullptr) {
        page->RUnlatch();
        buffer_pool_manager_->UnpinPage(page->GetPageId(), false);
        return nullptr;
      }
      child_page->RLatch();
      page->RUnlatch();
      buffer_pool_manager_->UnpinPage(page->GetPageId(), false);
      page = child_page;
    }
  }
}

/*
 * Return the only value that associated with input key
 * This method is used for point query
 * @return : true means key exists
 */
INDEX_TEMPLATE_ARGUMENTS
auto BPLUSTREE_TYPE::GetValue(const KeyType &key, std::vector<ValueType> *result, Transaction *transaction) -> bool {
  Page *leaf_page = FindLeafPage(key);
  if (leaf_page == nullptr) {
    return false;
  }
  auto *leaf = reinterpret_cast<LeafPage *>(leaf_page->GetData());
  int idx = leaf->Lookup(key, comparator_);
  bool found = idx < leaf->GetSize() && comparator_(leaf->KeyAt(idx), key) == 0;
  if (found && result != nullptr) {
    result->push_back(leaf->ValueAt(idx));
  }
  leaf_page->RUnlatch();
  buffer_pool_manager_->UnpinPage(leaf_page->GetPageId(), false);
  return found;
}

/*****************************************************************************
 * INSERTION
 *****************************************************************************/
/*
 * 释放单个页面：解锁 + 取消 pin（脏页写回），并从 transaction 的 page set 中移除。
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::ReleasePage(Page *page, Transaction *transaction) {
  page_id_t page_id = page->GetPageId();
  page->WUnlatch();
  buffer_pool_manager_->UnpinPage(page_id, true);
  if (transaction != nullptr) {
    auto page_set = transaction->GetPageSet();
    page_set->erase(std::remove(page_set->begin(), page_set->end(), page), page_set->end());
  }
}

INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::ReleasePath(std::deque<Page *> *path, Transaction *transaction) {
  while (!path->empty()) {
    ReleasePage(path->front(), transaction);
    path->pop_front();
  }
}

/*
 * 分裂叶子页面：原页面保留左半部分，新建的右半页面接在链表上。
 * @return 新页面的 page id，失败返回 INVALID_PAGE_ID
 */
INDEX_TEMPLATE_ARGUMENTS
auto BPLUSTREE_TYPE::SplitLeaf(LeafPage *leaf, KeyType *separator) -> page_id_t {
  page_id_t new_page_id = INVALID_PAGE_ID;
  Page *new_page = buffer_pool_manager_->NewPage(&new_page_id);
  if (new_page == nullptr) {
    return INVALID_PAGE_ID;
  }
  auto *new_leaf = reinterpret_cast<LeafPage *>(new_page->GetData());
  new_leaf->Init(new_page_id, leaf->GetParentPageId(), leaf_max_size_);
  int size = leaf->GetSize();
  int mid = size / 2;
  for (int i = mid; i < size; i++) {
    new_leaf->SetItem(i - mid, leaf->GetItem(i));
  }
  new_leaf->SetSize(size - mid);
  leaf->SetSize(mid);
  new_leaf->SetNextPageId(leaf->GetNextPageId());
  leaf->SetNextPageId(new_page_id);
  *separator = new_leaf->KeyAt(0);
  buffer_pool_manager_->UnpinPage(new_page_id, true);
  return new_page_id;
}

/*
 * 分裂内部页面：原页面保留左半，右半搬到新页面；mid 处的 key 作为 separator 提升到父页。
 */
INDEX_TEMPLATE_ARGUMENTS
auto BPLUSTREE_TYPE::SplitInternal(InternalPage *node, KeyType *separator) -> page_id_t {
  page_id_t new_page_id = INVALID_PAGE_ID;
  Page *new_page = buffer_pool_manager_->NewPage(&new_page_id);
  if (new_page == nullptr) {
    return INVALID_PAGE_ID;
  }
  auto *new_node = reinterpret_cast<InternalPage *>(new_page->GetData());
  new_node->Init(new_page_id, node->GetParentPageId(), internal_max_size_);
  int size = node->GetSize();
  int mid = size / 2;
  *separator = node->KeyAt(mid);
  for (int i = mid; i < size; i++) {
    new_node->SetItem(i - mid, node->GetItem(i));
  }
  new_node->SetSize(size - mid);
  new_node->SetKeyAt(0, *separator);  // 0 号 key 无效，仅占位
  node->SetSize(mid);
  // 修正右半页所有孩子的父亲指针
  for (int i = 0; i < new_node->GetSize(); i++) {
    page_id_t child_id = new_node->ValueAt(i);
    Page *child_page = buffer_pool_manager_->FetchPage(child_id);
    if (child_page != nullptr) {
      reinterpret_cast<BPlusTreePage *>(child_page->GetData())->SetParentPageId(new_page_id);
      buffer_pool_manager_->UnpinPage(child_id, true);
    }
  }
  buffer_pool_manager_->UnpinPage(new_page_id, true);
  return new_page_id;
}

/*
 * 原根分裂后创建新的根，两个孩子分别为 left_page 和 right_page_id。
 */
INDEX_TEMPLATE_ARGUMENTS
auto BPLUSTREE_TYPE::CreateNewRoot(Page *left_page, const KeyType &separator, page_id_t right_page_id) -> page_id_t {
  page_id_t new_root_id = INVALID_PAGE_ID;
  Page *root_page = buffer_pool_manager_->NewPage(&new_root_id);
  if (root_page == nullptr) {
    return INVALID_PAGE_ID;
  }
  auto *left_node = reinterpret_cast<BPlusTreePage *>(left_page->GetData());
  auto *new_root = reinterpret_cast<InternalPage *>(root_page->GetData());
  new_root->Init(new_root_id, INVALID_PAGE_ID, internal_max_size_);
  new_root->SetSize(2);
  new_root->SetKeyAt(0, KeyType());  // 内部页 0 号 key 无效
  new_root->SetValueAt(0, left_node->GetPageId());
  new_root->SetKeyAt(1, separator);
  new_root->SetValueAt(1, right_page_id);
  left_node->SetParentPageId(new_root_id);
  Page *right_page = buffer_pool_manager_->FetchPage(right_page_id);
  if (right_page != nullptr) {
    reinterpret_cast<BPlusTreePage *>(right_page->GetData())->SetParentPageId(new_root_id);
    buffer_pool_manager_->UnpinPage(right_page_id, true);
  }
  root_page_id_.store(new_root_id);
  UpdateRootPageId(false);
  buffer_pool_manager_->UnpinPage(new_root_id, true);
  return new_root_id;
}

/*
 * Insert constant key & value pair into b+ tree
 * if current tree is empty, start new tree, update root page id and insert
 * entry, otherwise insert into leaf page.
 * @return: since we only support unique key, if user try to insert duplicate
 * keys return false, otherwise return true.
 */
INDEX_TEMPLATE_ARGUMENTS
auto BPLUSTREE_TYPE::Insert(const KeyType &key, const ValueType &value, Transaction *transaction) -> bool {
  for (;;) {
  // 1. 空树：建第一个叶子作为根
  if (root_page_id_.load() == INVALID_PAGE_ID) {
    root_latch_.lock();
    if (root_page_id_.load() == INVALID_PAGE_ID) {
      page_id_t new_page_id = INVALID_PAGE_ID;
      Page *page = buffer_pool_manager_->NewPage(&new_page_id);
      if (page == nullptr) {
        root_latch_.unlock();
        return false;
      }
      page->WLatch();
      auto *leaf = reinterpret_cast<LeafPage *>(page->GetData());
      leaf->Init(new_page_id, INVALID_PAGE_ID, leaf_max_size_);
      leaf->InsertAt(0, MappingType(key, value));
      root_page_id_.store(new_page_id);
      UpdateRootPageId(true);
      page->WUnlatch();
      buffer_pool_manager_->UnpinPage(new_page_id, true);
      root_latch_.unlock();
      return true;
    }
    root_latch_.unlock();
  }
  page_id_t expected_root = root_page_id_.load();
  if (expected_root == INVALID_PAGE_ID) {
    continue;
  }
  Page *root_page = buffer_pool_manager_->FetchPage(expected_root);
  if (root_page == nullptr) {
    return false;
  }

    root_page->WLatch();
    // 等锁期间根被换掉（其他线程分裂了根），重新查找
    if (root_page_id_.load() != expected_root) {
      root_page->WUnlatch();
      buffer_pool_manager_->UnpinPage(expected_root, false);
      continue;
    }

    // 2. 自上而下加写锁，并做 latch crabbing
    std::deque<Page *> path;
    path.push_back(root_page);
    if (transaction != nullptr) {
      transaction->AddIntoPageSet(root_page);
    }
    while (true) {
      auto *node = reinterpret_cast<BPlusTreePage *>(path.back()->GetData());
      if (node->IsLeafPage()) {
        break;
      }
      auto *internal = reinterpret_cast<InternalPage *>(node);
      int idx = internal->Lookup(key, comparator_);
      page_id_t child_id = internal->ValueAt(idx);
      Page *child_page = buffer_pool_manager_->FetchPage(child_id);
      if (child_page == nullptr) {
        ReleasePath(&path, transaction);
        return false;
      }
      child_page->WLatch();
      path.push_back(child_page);
      if (transaction != nullptr) {
        transaction->AddIntoPageSet(child_page);
      }
      // 父亲“安全”（再插一个 key 也不满）时，更上面的祖先都不可能被本次操作改动，可以提前放锁
      auto *parent_node = reinterpret_cast<BPlusTreePage *>(path[path.size() - 2]->GetData());
      if (parent_node->GetSize() + 1 < parent_node->GetMaxSize()) {
        while (path.size() > 2) {
          ReleasePage(path.front(), transaction);
          path.pop_front();
        }
      }
    }

    // 3. 在叶子页面中插入
    Page *leaf_page = path.back();
    auto *leaf = reinterpret_cast<LeafPage *>(leaf_page->GetData());
    int idx = leaf->Lookup(key, comparator_);
    if (idx < leaf->GetSize() && comparator_(leaf->KeyAt(idx), key) == 0) {
      ReleasePath(&path, transaction);
      return false;  // 唯一索引，重复 key 插入失败
    }
    leaf->InsertAt(idx, MappingType(key, value));
    if (leaf->GetSize() < leaf->GetMaxSize()) {
      ReleasePath(&path, transaction);
      return true;
    }

    // 4. 叶子满了 -> 分裂，必要时向上递归
    KeyType key_to_move;
    page_id_t right_page_id = SplitLeaf(leaf, &key_to_move);
    if (right_page_id == INVALID_PAGE_ID) {
      ReleasePath(&path, transaction);
      return false;
    }
    int leaf_pos = static_cast<int>(path.size()) - 1;
    Page *left_page = path[leaf_pos];
    int parent_pos = leaf_pos - 1;
    while (true) {
      if (parent_pos < 0) {
        // 老根（叶子）分裂，新建根
        page_id_t new_root_id = CreateNewRoot(left_page, key_to_move, right_page_id);
        ReleasePath(&path, transaction);
        return new_root_id != INVALID_PAGE_ID;
      }
      Page *parent_page = path[parent_pos];
      auto *parent = reinterpret_cast<InternalPage *>(parent_page->GetData());
      page_id_t left_page_id = reinterpret_cast<BPlusTreePage *>(left_page->GetData())->GetPageId();
      int insert_pos = 0;
      while (insert_pos < parent->GetSize() && parent->ValueAt(insert_pos) != left_page_id) {
        insert_pos++;
      }
      parent->InsertAt(insert_pos + 1, key_to_move, right_page_id);
      if (parent->GetSize() < parent->GetMaxSize()) {
        ReleasePath(&path, transaction);
        return true;
      }
      // 父页也满了，继续向上分裂
      KeyType up_key;
      page_id_t new_internal_id = SplitInternal(parent, &up_key);
      if (new_internal_id == INVALID_PAGE_ID) {
        ReleasePath(&path, transaction);
        return false;
      }
      left_page = parent_page;
      key_to_move = up_key;
      right_page_id = new_internal_id;
      parent_pos--;
    }
  }
}

/*****************************************************************************
 * REMOVE
 *****************************************************************************/
/*
 * Delete key & value pair associated with input key
 * If current tree is empty, return immediately.
 * If not, User needs to first find the right leaf page as deletion target, then
 * delete entry from leaf page. Remember to deal with redistribute or merge if
 * necessary.
 */
/*****************************************************************************
 * REMOVE / REBALANCE  —— qhy
 *****************************************************************************/
/*
 * 释放删除路径上剩余页面：与 sjw 的 ReleasePath 相同，但不假设页面还在事务 page set 中。
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::ReleaseDeletePath(std::deque<Page *> *path, Transaction *transaction) {
  while (!path->empty()) {
    Page *page = path->front();
    path->pop_front();
    page_id_t page_id = page->GetPageId();
    page->WUnlatch();
    buffer_pool_manager_->UnpinPage(page_id, true);
    if (transaction != nullptr) {
      auto page_set = transaction->GetPageSet();
      page_set->erase(std::remove(page_set->begin(), page_set->end(), page), page_set->end());
    }
  }
}

/*
 * 释放“已经被合并掉”或“被根收缩淘汰”的页面。
 * 调用前必须持有该页面的 WLatch；调用后该页面锁、pin、事务账本都被清理。
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::DeleteVictimPage(Page *page, Transaction *transaction) {
  page_id_t page_id = page->GetPageId();
  page->WUnlatch();
  buffer_pool_manager_->UnpinPage(page_id, true);
  buffer_pool_manager_->DeletePage(page_id);
  if (transaction != nullptr) {
    transaction->AddIntoDeletedPageSet(page_id);
    auto page_set = transaction->GetPageSet();
    page_set->erase(std::remove(page_set->begin(), page_set->end(), page), page_set->end());
  }
}

/*
 * 只修改某个子页面的 parent_page_id，不获取子页面的 latch。
 * 父页面已经被 WLatch 住，因此不会有其他线程同时修改这个子指针。
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::UpdateChildParentId(page_id_t child_id, page_id_t parent_id) {
  Page *child_page = buffer_pool_manager_->FetchPage(child_id);
  if (child_page == nullptr) {
    return;
  }
  reinterpret_cast<BPlusTreePage *>(child_page->GetData())->SetParentPageId(parent_id);
  buffer_pool_manager_->UnpinPage(child_id, true);
}

/*
 * 借位（redistribute）。
 * InternalPage 的 array_[0].key 永远是无效的占位符：
 *   - node 在左、从右兄弟借：右兄弟的 0 号孩子搬到 node 末尾，旧的父分隔键成为该孩子的下界；
 *   - node 在右、从左兄弟借：左兄弟的最后一个孩子搬到 node 开头，旧分隔键下移成 node 的 1 号 key。
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::Redistribute(BPlusTreePage *node, BPlusTreePage *sibling, InternalPage *parent, int slot,
                                  bool node_is_left, bool is_leaf) {
  if (is_leaf) {
    auto *leaf = reinterpret_cast<LeafPage *>(node);
    auto *sib = reinterpret_cast<LeafPage *>(sibling);
    if (node_is_left) {
      // 从右兄弟借最小的 key
      leaf->InsertAt(leaf->GetSize(), sib->GetItem(0));
      sib->RemoveAt(0);
      parent->SetKeyAt(slot + 1, sib->KeyAt(0));
    } else {
      // 从左兄弟借最大的 key
      int last = sib->GetSize() - 1;
      leaf->InsertAt(0, sib->GetItem(last));
      sib->RemoveAt(last);
      parent->SetKeyAt(slot, leaf->KeyAt(0));
    }
    return;
  }

  auto *inner = reinterpret_cast<InternalPage *>(node);
  auto *sib = reinterpret_cast<InternalPage *>(sibling);
  if (node_is_left) {
    KeyType old_separator = parent->KeyAt(slot + 1);
    KeyType new_separator = sib->KeyAt(1);  // 右兄弟新 0 号孩子的下界
    page_id_t moved = sib->ValueAt(0);

    inner->InsertAt(inner->GetSize(), KeyType(), moved);
    inner->SetKeyAt(inner->GetSize() - 1, old_separator);
    sib->RemoveAt(0);
    parent->SetKeyAt(slot + 1, new_separator);
    UpdateChildParentId(moved, inner->GetPageId());
  } else {
    int last = sib->GetSize() - 1;
    KeyType old_separator = parent->KeyAt(slot);
    KeyType new_separator = sib->KeyAt(last);  // 被搬走孩子的下界
    page_id_t moved = sib->ValueAt(last);

    inner->InsertAt(0, KeyType(), moved);
    inner->SetKeyAt(1, old_separator);  // InsertAt 把旧的 0 号槽推到了 1 号槽，补回分隔键
    sib->RemoveAt(last);
    parent->SetKeyAt(slot, new_separator);
    UpdateChildParentId(moved, inner->GetPageId());
  }
}

/*
 * 合并。merge_sibling_into_node=true：node 保留；否则 sibling 保留。
 * 内部页合并时，父页的分隔键要“下推”成为被搬过来第一个孩子的下界。
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::Coalesce(BPlusTreePage *node, BPlusTreePage *sibling, InternalPage *parent, int slot,
                              bool merge_sibling_into_node, bool is_leaf) {
  if (is_leaf) {
    auto *dst = reinterpret_cast<LeafPage *>(merge_sibling_into_node ? node : sibling);
    auto *src = reinterpret_cast<LeafPage *>(merge_sibling_into_node ? sibling : node);
    for (int i = 0; i < src->GetSize(); ++i) {
      dst->InsertAt(dst->GetSize(), src->GetItem(i));
    }
    dst->SetNextPageId(src->GetNextPageId());
    parent->RemoveAt(merge_sibling_into_node ? slot + 1 : slot);
    return;
  }

  auto *dst = reinterpret_cast<InternalPage *>(merge_sibling_into_node ? node : sibling);
  auto *src = reinterpret_cast<InternalPage *>(merge_sibling_into_node ? sibling : node);
  int separator_index = merge_sibling_into_node ? slot + 1 : slot;
  KeyType separator = parent->KeyAt(separator_index);

  dst->InsertAt(dst->GetSize(), separator, src->ValueAt(0));
  UpdateChildParentId(src->ValueAt(0), dst->GetPageId());
  for (int i = 1; i < src->GetSize(); ++i) {
    page_id_t child_id = src->ValueAt(i);
    dst->InsertAt(dst->GetSize(), src->KeyAt(i), child_id);
    UpdateChildParentId(child_id, dst->GetPageId());
  }
  parent->RemoveAt(separator_index);
}

/*
 * 删除后的自底向上重平衡。
 * path[0] 是根，path.back() 是叶；level 表示发生下溢的层。
 * 调用时 path 上所有页面都被 WLatch + pin 住， siblings 在父页锁保护下临时加锁。
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::AdjustAfterDeletion(std::deque<Page *> *path, int level, Transaction *transaction) {
  if (path->empty() || level < 0 || level >= static_cast<int>(path->size())) {
    return;
  }
  Page *page = (*path)[level];
  auto *node = reinterpret_cast<BPlusTreePage *>(page->GetData());

  // ---------- 根页面：不适用普通 min_size，单独处理 ----------
  if (node->IsRootPage()) {
    if (node->IsLeafPage()) {
      if (node->GetSize() == 0) {
        root_page_id_.store(INVALID_PAGE_ID);
        UpdateRootPageId(false);
        DeleteVictimPage(page, transaction);
        path->clear();
      }
      return;
    }

    auto *root = reinterpret_cast<InternalPage *>(node);
    if (root->GetSize() == 1) {
      page_id_t child_id = root->ValueAt(0);
      Page *child = nullptr;
      bool child_already_held = false;
      for (size_t i = 1; i < path->size(); ++i) {
        if ((*path)[i]->GetPageId() == child_id) {
          child = (*path)[i];
          child_already_held = true;
          break;
        }
      }
      if (child == nullptr) {
        child = buffer_pool_manager_->FetchPage(child_id);
        if (child == nullptr) {
          return;
        }
        child->WLatch();
        if (transaction != nullptr) {
          transaction->AddIntoPageSet(child);
        }
      }
      reinterpret_cast<BPlusTreePage *>(child->GetData())->SetParentPageId(INVALID_PAGE_ID);
      root_page_id_.store(child_id);
      UpdateRootPageId(false);

      DeleteVictimPage(page, transaction);  // 老根退场
      if (child_already_held) {
        path->erase(path->begin() + level);  // 删掉老根，孩子自动顶到 level
      } else {
        (*path)[level] = child;
      }
      // 新根如果仍然只有一个孩子（或空叶子），继续收缩
      AdjustAfterDeletion(path, level, transaction);
    }
    return;
  }

  // ---------- 非根页面：先借后并 ----------
  InternalPage *parent = reinterpret_cast<InternalPage *>((*path)[level - 1]->GetData());
  int slot = 0;
  while (slot < parent->GetSize() && parent->ValueAt(slot) != page->GetPageId()) {
    ++slot;
  }
  if (slot >= parent->GetSize()) {
    return;
  }
  const bool is_leaf = node->IsLeafPage();
  bool handled = false;

  // 优先向右兄弟借 / 与右兄弟合并
  if (slot + 1 < parent->GetSize()) {
    Page *right_page = buffer_pool_manager_->FetchPage(parent->ValueAt(slot + 1));
    if (right_page != nullptr) {
      right_page->WLatch();
      auto *right = reinterpret_cast<BPlusTreePage *>(right_page->GetData());
      if (right->GetSize() > right->GetMinSize()) {
        Redistribute(node, right, parent, slot, true, is_leaf);
        right_page->WUnlatch();
        buffer_pool_manager_->UnpinPage(right->GetPageId(), true);
      } else {
        Coalesce(node, right, parent, slot, true, is_leaf);
        DeleteVictimPage(right_page, transaction);  // 内部已经 unlatch + unpin + delete
      }
      handled = true;
    }
  }

  // 没有右兄弟（或不可用）时，向左兄弟借 / 合并进左兄弟
  if (!handled && slot > 0) {
    Page *left_page = buffer_pool_manager_->FetchPage(parent->ValueAt(slot - 1));
    if (left_page != nullptr) {
      left_page->WLatch();
      auto *left = reinterpret_cast<BPlusTreePage *>(left_page->GetData());
      if (left->GetSize() > left->GetMinSize()) {
        Redistribute(node, left, parent, slot, false, is_leaf);
        left_page->WUnlatch();
        buffer_pool_manager_->UnpinPage(left->GetPageId(), true);
      } else {
        Coalesce(node, left, parent, slot, false, is_leaf);
        left_page->WUnlatch();
        buffer_pool_manager_->UnpinPage(left->GetPageId(), true);
        DeleteVictimPage(page, transaction);
        path->erase(path->begin() + level);
      }
      handled = true;
    }
  }

  if (!handled) {
    // 父页只有当前这一个孩子时，叶子无处可借；此时只能让父页继续向上收缩
    if (parent->GetSize() < parent->GetMinSize()) {
      AdjustAfterDeletion(path, level - 1, transaction);
    }
    return;
  }
  if (parent->GetSize() < parent->GetMinSize()) {
    AdjustAfterDeletion(path, level - 1, transaction);
  }
}

/*
 * Delete key & value pair associated with input key
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::Remove(const KeyType &key, Transaction *transaction) {
  for (;;) {
    page_id_t root_id = root_page_id_.load();
    if (root_id == INVALID_PAGE_ID) {
      return;
    }
    Page *root_page = buffer_pool_manager_->FetchPage(root_id);
    if (root_page == nullptr) {
      return;
    }
    root_page->WLatch();
    if (root_page_id_.load() != root_id) {
      root_page->WUnlatch();
      buffer_pool_manager_->UnpinPage(root_id, false);
      continue;  // 等锁期间根被换掉，重试
    }

    // 自顶向下加写锁；删除可能向上传播，因此整条路径的锁一直持有到操作结束
    std::deque<Page *> path;
    path.push_back(root_page);
    if (transaction != nullptr) {
      transaction->AddIntoPageSet(root_page);
    }
    while (true) {
      auto *node = reinterpret_cast<BPlusTreePage *>(path.back()->GetData());
      if (node->IsLeafPage()) {
        break;
      }
      auto *internal = reinterpret_cast<InternalPage *>(node);
      page_id_t child_id = internal->ValueAt(internal->Lookup(key, comparator_));
      Page *child = buffer_pool_manager_->FetchPage(child_id);
      if (child == nullptr) {
        ReleaseDeletePath(&path, transaction);
        return;
      }
      child->WLatch();
      path.push_back(child);
      if (transaction != nullptr) {
        transaction->AddIntoPageSet(child);
      }
    }

    auto *leaf = reinterpret_cast<LeafPage *>(path.back()->GetData());
    int idx = leaf->Lookup(key, comparator_);
    if (idx >= leaf->GetSize() || comparator_(leaf->KeyAt(idx), key) != 0) {
      ReleaseDeletePath(&path, transaction);
      return;  // key 不存在
    }
    leaf->RemoveAt(idx);

    if (leaf->GetSize() < leaf->GetMinSize()) {
      AdjustAfterDeletion(&path, static_cast<int>(path.size()) - 1, transaction);
    }
    ReleaseDeletePath(&path, transaction);
    return;
  }
}

/*****************************************************************************
 * INDEX ITERATOR
 *****************************************************************************/
/*
 * Input parameter is void, find the leftmost leaf page first, then construct
 * index iterator
 * @return : index iterator
 */
INDEX_TEMPLATE_ARGUMENTS
auto BPLUSTREE_TYPE::Begin() -> INDEXITERATOR_TYPE {
  page_id_t root_id = root_page_id_.load();
  if (root_id == INVALID_PAGE_ID) {
    return INDEXITERATOR_TYPE(nullptr, 0, buffer_pool_manager_);
  }
  Page *page = buffer_pool_manager_->FetchPage(root_id);
  if (page == nullptr) {
    return INDEXITERATOR_TYPE(nullptr, 0, buffer_pool_manager_);
  }
  auto *node = reinterpret_cast<BPlusTreePage *>(page->GetData());
  while (!node->IsLeafPage()) {
    page_id_t child_id = reinterpret_cast<InternalPage *>(node)->ValueAt(0);
    buffer_pool_manager_->UnpinPage(page->GetPageId(), false);
    page = buffer_pool_manager_->FetchPage(child_id);
    if (page == nullptr) {
      return INDEXITERATOR_TYPE(nullptr, 0, buffer_pool_manager_);
    }
    node = reinterpret_cast<BPlusTreePage *>(page->GetData());
  }
  return INDEXITERATOR_TYPE(page, 0, buffer_pool_manager_);
}

/*
 * Input parameter is low key, find the leaf page that contains the input key
 * first, then construct index iterator
 * @return : index iterator
 */
INDEX_TEMPLATE_ARGUMENTS
auto BPLUSTREE_TYPE::Begin(const KeyType &key) -> INDEXITERATOR_TYPE {
  Page *page = FindLeafPage(key);  // 返回已 RLatch + pin 的叶子
  if (page == nullptr) {
    return INDEXITERATOR_TYPE(nullptr, 0, buffer_pool_manager_);
  }
  page->RUnlatch();  // 迭代器自己持有 pin，不再持有锁
  auto *leaf = reinterpret_cast<LeafPage *>(page->GetData());
  int idx = leaf->Lookup(key, comparator_);
  while (idx >= leaf->GetSize()) {
    page_id_t next_id = leaf->GetNextPageId();
    buffer_pool_manager_->UnpinPage(page->GetPageId(), false);
    if (next_id == INVALID_PAGE_ID) {
      return INDEXITERATOR_TYPE(nullptr, 0, buffer_pool_manager_);
    }
    page = buffer_pool_manager_->FetchPage(next_id);
    if (page == nullptr) {
      return INDEXITERATOR_TYPE(nullptr, 0, buffer_pool_manager_);
    }
    leaf = reinterpret_cast<LeafPage *>(page->GetData());
    idx = 0;
  }
  return INDEXITERATOR_TYPE(page, idx, buffer_pool_manager_);
}

/*
 * Input parameter is void, construct an index iterator representing the end
 * of the key/value pair in the leaf node
 * @return : index iterator
 */
INDEX_TEMPLATE_ARGUMENTS
auto BPLUSTREE_TYPE::End() -> INDEXITERATOR_TYPE { return INDEXITERATOR_TYPE(nullptr, 0, buffer_pool_manager_); }

/**
 * @return Page id of the root of this tree
 */
INDEX_TEMPLATE_ARGUMENTS
auto BPLUSTREE_TYPE::GetRootPageId() -> page_id_t { return root_page_id_.load(); }

/*****************************************************************************
 * UTILITIES AND DEBUG
 *****************************************************************************/
/*
 * Update/Insert root page id in header page(where page_id = 0, header_page is
 * defined under include/page/header_page.h)
 * Call this method everytime root page id is changed.
 * @parameter: insert_record      default value is false. When set to true,
 * insert a record <index_name, root_page_id> into header page instead of
 * updating it.
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::UpdateRootPageId(int insert_record) {
  auto *header_page = static_cast<HeaderPage *>(buffer_pool_manager_->FetchPage(HEADER_PAGE_ID));
  if (header_page == nullptr) {
    return;
  }
  if (insert_record != 0) {
    // 首次建索引：插一条新记录；若同名记录已存在（删空后重新建根），退化为更新
    if (!header_page->InsertRecord(index_name_, root_page_id_)) {
      header_page->UpdateRecord(index_name_, root_page_id_);
    }
  } else {
    // update root_page_id in header_page
    header_page->UpdateRecord(index_name_, root_page_id_);
  }

  buffer_pool_manager_->UnpinPage(HEADER_PAGE_ID, true);
}

/*
 * This method is used for test only
 * Read data from file and insert one by one
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::InsertFromFile(const std::string &file_name, Transaction *transaction) {
  int64_t key;
  std::ifstream input(file_name);
  while (input) {
    input >> key;

    KeyType index_key;
    index_key.SetFromInteger(key);
    RID rid(key);
    Insert(index_key, rid, transaction);
  }
}
/*
 * This method is used for test only
 * Read data from file and remove one by one
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::RemoveFromFile(const std::string &file_name, Transaction *transaction) {
  int64_t key;
  std::ifstream input(file_name);
  while (input) {
    input >> key;
    KeyType index_key;
    index_key.SetFromInteger(key);
    Remove(index_key, transaction);
  }
}

/**
 * This method is used for debug only, You don't need to modify
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::Draw(BufferPoolManager *bpm, const std::string &outf) {
  if (IsEmpty()) {
    LOG_WARN("Draw an empty tree");
    return;
  }
  std::ofstream out(outf);
  out << "digraph G {" << std::endl;
  ToGraph(reinterpret_cast<BPlusTreePage *>(bpm->FetchPage(root_page_id_)->GetData()), bpm, out);
  out << "}" << std::endl;
  out.flush();
  out.close();
}

/**
 * This method is used for debug only, You don't need to modify
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::Print(BufferPoolManager *bpm) {
  if (IsEmpty()) {
    LOG_WARN("Print an empty tree");
    return;
  }
  ToString(reinterpret_cast<BPlusTreePage *>(bpm->FetchPage(root_page_id_)->GetData()), bpm);
}

/**
 * This method is used for debug only, You don't need to modify
 * @tparam KeyType
 * @tparam ValueType
 * @tparam KeyComparator
 * @param page
 * @param bpm
 * @param out
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::ToGraph(BPlusTreePage *page, BufferPoolManager *bpm, std::ofstream &out) const {
  std::string leaf_prefix("LEAF_");
  std::string internal_prefix("INT_");
  if (page->IsLeafPage()) {
    auto *leaf = reinterpret_cast<LeafPage *>(page);
    // Print node name
    out << leaf_prefix << leaf->GetPageId();
    // Print node properties
    out << "[shape=plain color=green ";
    // Print data of the node
    out << "label=<<TABLE BORDER=\"0\" CELLBORDER=\"1\" CELLSPACING=\"0\" CELLPADDING=\"4\">\n";
    // Print data
    out << "<TR><TD COLSPAN=\"" << leaf->GetSize() << "\">P=" << leaf->GetPageId() << "</TD></TR>\n";
    out << "<TR><TD COLSPAN=\"" << leaf->GetSize() << "\">"
        << "max_size=" << leaf->GetMaxSize() << ",min_size=" << leaf->GetMinSize() << ",size=" << leaf->GetSize()
        << "</TD></TR>\n";
    out << "<TR>";
    for (int i = 0; i < leaf->GetSize(); i++) {
      out << "<TD>" << leaf->KeyAt(i) << "</TD>\n";
    }
    out << "</TR>";
    // Print table end
    out << "</TABLE>>];\n";
    // Print Leaf node link if there is a next page
    if (leaf->GetNextPageId() != INVALID_PAGE_ID) {
      out << leaf_prefix << leaf->GetPageId() << " -> " << leaf_prefix << leaf->GetNextPageId() << ";\n";
      out << "{rank=same " << leaf_prefix << leaf->GetPageId() << " " << leaf_prefix << leaf->GetNextPageId() << "};\n";
    }

    // Print parent links if there is a parent
    if (leaf->GetParentPageId() != INVALID_PAGE_ID) {
      out << internal_prefix << leaf->GetParentPageId() << ":p" << leaf->GetPageId() << " -> " << leaf_prefix
          << leaf->GetPageId() << ";\n";
    }
  } else {
    auto *inner = reinterpret_cast<InternalPage *>(page);
    // Print node name
    out << internal_prefix << inner->GetPageId();
    // Print node properties
    out << "[shape=plain color=pink ";  // why not?
    // Print data of the node
    out << "label=<<TABLE BORDER=\"0\" CELLBORDER=\"1\" CELLSPACING=\"0\" CELLPADDING=\"4\">\n";
    // Print data
    out << "<TR><TD COLSPAN=\"" << inner->GetSize() << "\">P=" << inner->GetPageId() << "</TD></TR>\n";
    out << "<TR><TD COLSPAN=\"" << inner->GetSize() << "\">"
        << "max_size=" << inner->GetMaxSize() << ",min_size=" << inner->GetMinSize() << ",size=" << inner->GetSize()
        << "</TD></TR>\n";
    out << "<TR>";
    for (int i = 0; i < inner->GetSize(); i++) {
      out << "<TD PORT=\"p" << inner->ValueAt(i) << "\">";
      if (i > 0) {
        out << inner->KeyAt(i);
      } else {
        out << " ";
      }
      out << "</TD>\n";
    }
    out << "</TR>";
    // Print table end
    out << "</TABLE>>];\n";
    // Print Parent link
    if (inner->GetParentPageId() != INVALID_PAGE_ID) {
      out << internal_prefix << inner->GetParentPageId() << ":p" << inner->GetPageId() << " -> " << internal_prefix
          << inner->GetPageId() << ";\n";
    }
    // Print leaves
    for (int i = 0; i < inner->GetSize(); i++) {
      auto child_page = reinterpret_cast<BPlusTreePage *>(bpm->FetchPage(inner->ValueAt(i))->GetData());
      ToGraph(child_page, bpm, out);
      if (i > 0) {
        auto sibling_page = reinterpret_cast<BPlusTreePage *>(bpm->FetchPage(inner->ValueAt(i - 1))->GetData());
        if (!sibling_page->IsLeafPage() && !child_page->IsLeafPage()) {
          out << "{rank=same " << internal_prefix << sibling_page->GetPageId() << " " << internal_prefix
              << child_page->GetPageId() << "};\n";
        }
        bpm->UnpinPage(sibling_page->GetPageId(), false);
      }
    }
  }
  bpm->UnpinPage(page->GetPageId(), false);
}

/**
 * This function is for debug only, you don't need to modify
 * @tparam KeyType
 * @tparam ValueType
 * @tparam KeyComparator
 * @param page
 * @param bpm
 */
INDEX_TEMPLATE_ARGUMENTS
void BPLUSTREE_TYPE::ToString(BPlusTreePage *page, BufferPoolManager *bpm) const {
  if (page->IsLeafPage()) {
    auto *leaf = reinterpret_cast<LeafPage *>(page);
    std::cout << "Leaf Page: " << leaf->GetPageId() << " parent: " << leaf->GetParentPageId()
              << " next: " << leaf->GetNextPageId() << std::endl;
    for (int i = 0; i < leaf->GetSize(); i++) {
      std::cout << leaf->KeyAt(i) << ",";
    }
    std::cout << std::endl;
    std::cout << std::endl;
  } else {
    auto *internal = reinterpret_cast<InternalPage *>(page);
    std::cout << "Internal Page: " << internal->GetPageId() << " parent: " << internal->GetParentPageId() << std::endl;
    for (int i = 0; i < internal->GetSize(); i++) {
      std::cout << internal->KeyAt(i) << ": " << internal->ValueAt(i) << ",";
    }
    std::cout << std::endl;
    std::cout << std::endl;
    for (int i = 0; i < internal->GetSize(); i++) {
      ToString(reinterpret_cast<BPlusTreePage *>(bpm->FetchPage(internal->ValueAt(i))->GetData()), bpm);
    }
  }
  bpm->UnpinPage(page->GetPageId(), false);
}

template class BPlusTree<GenericKey<4>, RID, GenericComparator<4>>;
template class BPlusTree<GenericKey<8>, RID, GenericComparator<8>>;
template class BPlusTree<GenericKey<16>, RID, GenericComparator<16>>;
template class BPlusTree<GenericKey<32>, RID, GenericComparator<32>>;
template class BPlusTree<GenericKey<64>, RID, GenericComparator<64>>;

}  // namespace bustub

