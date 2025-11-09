#ifndef HASH_SET_REFINABLE_H
#define HASH_SET_REFINABLE_H

#include <cassert>
#include <vector>
#include <mutex>
#include <cstddef>
#include <atomic>
#include <functional>
#include <algorithm>
#include <thread>


#include "src/hash_set_base.h"

/* Main differences compared to textbook:
1. Resizing - uses a resize lock to ensure only one resizer at a time, instead 
of textbook version of using an atomic markable reference owner
2. Acquiring locks - instead of spinning in a loop until no other thread is 
resizing by checking owner, we acquire the bucket lock we want, then check that the 
shared pointer to the locks array hasnt changed since we acquired the lock - 
this ensures that no other thread has resized in the time taken to acquire the 
lock, changing the lock array.

The reason we made these changes, instead of using the atomic markable reference, 
as in the textbook was because C++ does not have built in support for atomic 
markable references, and implementing one ourselves would have been a tradeoff 
between complexity and performance. */


template <typename T>
class HashSetRefinable : public HashSetBase<T> {
 public:
  explicit HashSetRefinable(size_t initial_capacity) {
    auto buckets_ = std::make_shared<std::vector<std::vector<T>>>(initial_capacity); 
    /* Shared ptr to vector of buckets */
    std::atomic_store(&buckets_ptr_, buckets_);
    
    size_.store(0, std::memory_order_relaxed);
    
    auto locks_ = std::make_shared<std::vector<std::mutex>>(initial_capacity);
    /* Shared ptr to vector of mutexes */
    std::atomic_store(&locks_ptr_, locks_);
  }

  bool Add(T element) final {
    size_t hash = std::hash<T>()(element);
    
    /* Loop until add is successful */
    while (true) {
      auto buckets_ = std::atomic_load(&buckets_ptr_);
      auto locks_ = std::atomic_load(&locks_ptr_);

      /* Calculate bucket and lock indices */
      size_t bidx = hash % buckets_->size();
      size_t lidx = hash % locks_->size();
      
      std::unique_lock<std::mutex> lock((*locks_)[lidx]);

      /* Check that no resize has changed the buckets or locks shared pointers 
      since acquiring the lock */
      if (buckets_ != std::atomic_load(&buckets_ptr_) ||
          locks_ != std::atomic_load(&locks_ptr_)) {
            /* Table has been resized - retry */
            continue;
          }

      /* Check that element is not already present */
      auto &bucket = (*buckets_)[bidx];
      for (const auto &elem: bucket) {
        if (elem == element) {
          return false; 
        }
      }
      
      bucket.push_back(element);
      size_.fetch_add(1, std::memory_order_relaxed);
      
      /* Cheap local check before resizing */
      bool need_resize = (bucket.size() > bucketThreshold_);
      lock.unlock();

      if (need_resize) TryResize(buckets_, locks_);
      return true;
    }

  }


  bool Remove(T element) final {
    size_t hash = std::hash<T>()(element);
    
    /* Loop until remove is successful */
    while (true) {
      auto buckets_ = std::atomic_load(&buckets_ptr_);
      auto locks_ = std::atomic_load(&locks_ptr_);
      
      /* Calculate bucket and lock indices */
      size_t bidx = hash % buckets_->size();
      size_t lidx = hash % locks_->size();

      std::unique_lock<std::mutex> lock((*locks_)[lidx]);
      
      /* Check that no resize has changed the buckets or locks shared pointers
      since acquiring the lock */
      if (buckets_ != std::atomic_load(&buckets_ptr_) ||
          locks_ != std::atomic_load(&locks_ptr_)) {
            /* Table has been resized - retry */
            continue;
          }

      auto &bucket = (*buckets_)[bidx];
      
      /* Rehash elements */
      for (auto it = bucket.begin(); it != bucket.end(); ++it) {
        if (*it == element) {
          bucket.erase(it);
          size_.fetch_sub(1, std::memory_order_relaxed);
          return true;
        }
      }
      return false;
    }
  }


  [[nodiscard]] bool Contains(T element) final {
    size_t hash = std::hash<T>()(element);

    /* Loop until check is successful */
    while (true) {
      auto buckets_ = std::atomic_load(&buckets_ptr_);
      auto locks_ = std::atomic_load(&locks_ptr_);

      /* Calculate bucket and lock indices */
      size_t bidx = hash % buckets_->size();
      size_t lidx = hash % locks_->size();

      std::unique_lock<std::mutex> lock((*locks_)[lidx]);
      
      /* Check that no resize has changed the buckets or locks shared pointers
      since acquiring the lock */
      if (buckets_ != std::atomic_load(&buckets_ptr_) ||
          locks_ != std::atomic_load(&locks_ptr_)) {
            /* Table has been resized - retry */
            continue;
          }
      
      
      auto &bucket = (*buckets_)[bidx];
      for (const auto &e : bucket) {
        if (e == element) return true;
      }
      return false;
    }
  }

  [[nodiscard]] size_t Size() const final {
    return size_.load(std::memory_order_relaxed);
  }

 private: 
  std::atomic<size_t> size_{0};  
  std::shared_ptr<std::vector<std::vector<T>>> buckets_ptr_;
  std::shared_ptr<std::vector<std::mutex>> locks_ptr_;
  size_t bucketThreshold_ = 4;

  std::mutex resize_mutex_;
  

  void TryResize(std::shared_ptr<std::vector<std::vector<T>>> old_buckets,
                 std::shared_ptr<std::vector<std::mutex>> old_locks) {
    
    std::unique_lock<std::mutex> resize_lock(resize_mutex_, std::try_to_lock);
    if (!resize_lock.owns_lock()) {
      /* Another thread is resizing */
      return; 
    }
    /* Ensure caller's snapshot is still current */
    if (std::atomic_load(&buckets_ptr_) != old_buckets ||
        std::atomic_load(&locks_ptr_) != old_locks) {
      return;
    }

    /* Acquire all stripe locks */
    std::vector<std::unique_lock<std::mutex>> stripe_locks;
    stripe_locks.reserve(old_locks->size());
    for (size_t i = 0; i < old_locks->size(); ++i) stripe_locks.emplace_back((*old_locks)[i]);
    
    /* Re-check after acquiring stripe locks */
    if (std::atomic_load(&buckets_ptr_) != old_buckets ||
        std::atomic_load(&locks_ptr_) != old_locks) {
      return;
    }

    /* Check if resize is needed */
    for (const auto &bucket : *old_buckets) {
      if (bucket.size() <= bucketThreshold_) {
        /* No need to resize */
        return;
      }
    }

    bucketThreshold_ = bucketThreshold_ * 2;
    size_t newCapacity = old_buckets->size() * 2;
    auto new_buckets = std::make_shared<std::vector<std::vector<T>>>(newCapacity);
    /* make new bucket vector*/
    for (const auto &bucket : *old_buckets) {
      for (const auto &element : bucket) {
        size_t hash = std::hash<T>()(element);
        size_t index = hash % newCapacity;
        (*new_buckets)[index].push_back(element);
      }
    }
    /* new lock vector*/
    auto new_locks = std::make_shared<std::vector<std::mutex>>(newCapacity);

    /* update the shared pointers*/
    std::atomic_store(&buckets_ptr_, new_buckets);
    std::atomic_store(&locks_ptr_, new_locks);

  }
};

#endif  // HASH_SET_REFINABLE_H
