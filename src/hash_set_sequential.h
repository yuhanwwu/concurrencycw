#ifndef HASH_SET_SEQUENTIAL_H
#define HASH_SET_SEQUENTIAL_H

#include <cassert>
#include <vector>
#include <functional>
#include <algorithm>
#include <cstddef>
#include "src/hash_set_base.h"

/* 
Design notes:
This design is intentionally not thread safe and does not use any C++ 
concurrency features 
*/

template <typename T>
class HashSetSequential : public HashSetBase<T> {
 public:
  explicit HashSetSequential(size_t initial_capacity) {
    /* Use max here to ensure the initial capacity is at least 1 */
    initial_capacity = std::max<size_t>(initial_capacity, 1);
    buckets_ = std::vector<std::vector<T>>(initial_capacity);
    size_ = 0;
  }

  bool Add(T element) override {
    size_t hash = std::hash<T>()(element);

    /* Find corresponding bucket for element x */
    size_t index = hash % buckets_.size();
    auto &bucket = buckets_[index];

    /* Check if element is already in the bucket */
    for (const auto &elem: bucket) {
      if (elem == element) {
        /* Element already exists in the bucket */
        return false;
      }
    }
    /* Element is not in the set */

    bucket.push_back(element);
    size_++;

    /* Resize buckets if any bucket has more elements than bucketThreshold */
    if (Policy()) {
      Resize();
    }
    return true;
  }

  bool Remove(T element) override {
    /* Find bucket for element */
    size_t hash = std::hash<T>()(element);
    size_t index = hash % buckets_.size();
    auto &bucket = buckets_[index];

    /* Iterate through bucket to find and remove element, 
    return true if remove is successful */
    for (auto it = bucket.begin(); it != bucket.end(); ++it) {
      if (*it == element) {
        bucket.erase(it);
        --size_;
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] bool Contains(T element) override {
    /* Find bucket for element */
    size_t hash = std::hash<T>()(element);
    size_t index = hash % buckets_.size();
    const auto &bucket = buckets_[index];

    /* Iterate through bucket to find element*/
    for (const auto &elem: bucket) {
      if (elem == element) {
        return true;
      }
    }

    return false; 
  }

  [[nodiscard]] size_t Size() const override {
    return size_;
  }


private:
  /* Set bucketThreshold arbitrarily low */
  size_t bucketThreshold_ = 4;
  size_t size_;
  std::vector<std::vector<T>> buckets_;
  
  /* Policy checks if buckets need resizing with respect
  to bucketThreshold */
  [[nodiscard]] bool Policy() const {
    for (const auto &bucket : buckets_) {
      if (bucket.size() > bucketThreshold_) return true;
    }
    return false;
  }
  
  /* Resize doubles bucketThreshold, creates new buckets with double capacity
  and copies elements from old buckets to new buckets */
  void Resize() {
    bucketThreshold_ = bucketThreshold_ * 2;
    size_t oldCapacity = buckets_.size();
    size_t newCapacity = oldCapacity * 2;
    std::vector<std::vector<T>> oldBuckets = buckets_;
    buckets_ = std::vector<std::vector<T>>(newCapacity);
    for (size_t i = 0; i < newCapacity; i++) {
      buckets_[i] = std::vector<T>();
    }
    for (const auto &bucket : oldBuckets) {
      for (const auto &element : bucket) {
        size_t hash = std::hash<T>()(element);
        size_t index = hash % newCapacity;
        buckets_[index].push_back(element);
      }
    }
  }
};

#endif  // HASH_SET_SEQUENTIAL_H
