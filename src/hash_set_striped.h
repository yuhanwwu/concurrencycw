#ifndef HASH_SET_STRIPED_H
#define HASH_SET_STRIPED_H

#include <cassert>
#include <vector>
#include <mutex>
#include <cstddef>
#include <atomic>
#include <functional>
#include <algorithm>
#include <thread>

#include "src/hash_set_base.h"

/* Design notes:
  Use std::lock_guard for minimal RAII overhead in short critical sections.
- Resizing: one global resizer mutex (resize_mutex_) serializes attempts to resize. The actual
  Resize() acquires every stripe lock (in increasing index order) using movable std::unique_lock
  stored in a vector to avoid deadlock and to ensure exclusive access while rehashing.
- Size accounting: size_ is atomic and updated with memory_order_relaxed for low-overhead approximate size.

- Deviations from "The Art of Multiprocessor Programming":
  * Not lock-free: chosen for maintainability and lower implementation complexity.
  * TaMP’s resize() grabs all stripe locks right away and then checks a global condition (table length changed ).
  Our code first does a very cheap, local check under one stripe and only escalates to the expensive all-stripe acquisition 
  if the local heuristic suggests a problem. This reduces contention: most Adds will not trigger resize, so they avoid acquiring 
  a heavy global lock or blocking other threads trying to acquire other stripes. Keeps the common-case critical section very small 
  (single stripe locked briefly), so better throughput under normal workloads where resizes are rare.*/



template <typename T>
class HashSetStriped : public HashSetBase<T> {
 public:
  explicit HashSetStriped(size_t initial_capacity) {
    initial_capacity = std::max<size_t>(initial_capacity, 1);
    buckets_ = std::vector<std::vector<T>>(initial_capacity);
    size_.store(0, std::memory_order_relaxed);
    
    /* Create fixed number of stripe mutexes at construction time.
    Keeping locks_ fixed avoids complexity of moving/migrating mutexes. */
    locks_ = std::vector<std::mutex>(initial_capacity);
    /* Table will resize but not locks */
    stripeCount_ = initial_capacity;
  }
  
  bool Add(T element) final {
    size_t hash = std::hash<T>()(element);
    bool need_resize = false;

    /* Create new scope so the stripe lock is released when it finishes,
    reventing holding a stripe lock while holding other locks which 
    would cause a deadlock */
    { 
      std::lock_guard<std::mutex> lock(locks_[hash % stripeCount_]);
      size_t index = hash % buckets_.size();
      auto &bucket = buckets_[index];
      for (const auto &elem: bucket) {
      if (elem == element) {
        /* Element already exists */
        return false;  
      }
    }
    bucket.push_back(element);
    size_.fetch_add(1, std::memory_order_relaxed);

    /* Cheap local check first before acquiring all locks in Resize */
    need_resize = (bucket.size() > bucketThreshold_);

    }

    if (need_resize) {
      /* Global resizer mutex */
      std::lock_guard<std::mutex> resize_guard(resize_mutex_);

      /* Policy() will acquire all stripe locks safely */
      if (Policy()) Resize();
    }

    return true;
  }

  bool Remove(T element) final {
    size_t hash = std::hash<T>()(element);

    /* Single-stripe exclusive access for removal. */
    std::lock_guard<std::mutex> lock(locks_[hash % stripeCount_]);
    size_t index = hash % buckets_.size();
    auto &bucket = buckets_[index];
    for (auto it = bucket.begin(); it != bucket.end(); ++it) {
      if (*it == element) {
        /* O(n) in bucket; acceptable for small bucketThreshold_ */
        bucket.erase(it);
        size_.fetch_sub(1, std::memory_order_relaxed);
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] bool Contains(T element) final {
    size_t hash = std::hash<T>()(element);

    /* Protect the bucket while scanning. If high read concurrency is required, we can consider shared_mutex. */
    std::lock_guard<std::mutex> lock(locks_[hash % stripeCount_]);
    size_t index = hash % buckets_.size();
    auto &bucket = buckets_[index];
    for (const auto &elem: bucket) {
      if (elem == element) {
        return true;
      }
    }

    return false; 
  }

  [[nodiscard]] size_t Size() const final {
    /* Relaxed ordering chosen for performance. 
    Returns an approximate size; we can change ordering if exactness is required. */
    return size_.load(std::memory_order_relaxed);
  }

 private:
  std::atomic<size_t> size_;  
  std::vector<std::vector<T>> buckets_;
  std::vector<std::mutex> locks_;
  size_t bucketThreshold_ = 4;
  size_t stripeCount_;
  std::mutex resize_mutex_;
  
  [[nodiscard]] bool Policy() {
    /* Acquire every stripe lock in a consistent order using movable unique_locks stored in a vector.
    Using unique_lock is required because lock_guard is not movable and cannot be stored in a container. */
    std::vector<std::unique_lock<std::mutex>> guards;
    guards.reserve(stripeCount_);
    for (size_t i = 0; i < stripeCount_; ++i) guards.emplace_back(locks_[i]);

    /* Once all stripe locks are held, examine buckets safely. */
    for (const auto &bucket : buckets_) {
      if (bucket.size() > bucketThreshold_) {
        return true;
      }
    }

    return false;
  }
  
  void Resize() {
    /* Acquire all stripe locks (in increasing order) to prevent concurrent modifications while rehashing.
    This prevents data races and ensures a consistent view of buckets_ during rehash. */
    std::vector<std::unique_lock<std::mutex>> guards;
    guards.reserve(stripeCount_);
    for (size_t i = 0; i < stripeCount_; ++i) guards.emplace_back(locks_[i]);

    bucketThreshold_ = bucketThreshold_ * 2;
    size_t oldCapacity = buckets_.size();
    size_t newCapacity = oldCapacity * 2;

    /* Make a copy of old buckets and create new buckets container.
    Because we hold all stripe locks, swapping buckets_ is safe. */
    std::vector<std::vector<T>> oldBuckets = buckets_;
    buckets_ = std::vector<std::vector<T>>(newCapacity);
  
    /* Rehash into new buckets. */
    for (const auto &bucket : oldBuckets) {
      for (const auto &element : bucket) {
        size_t hash = std::hash<T>()(element);
        size_t index = hash % newCapacity;
        buckets_[index].push_back(element);
      }
    }

  }
};

#endif  // HASH_SET_STRIPED_H
