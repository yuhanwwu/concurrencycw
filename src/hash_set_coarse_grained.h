#ifndef HASH_SET_COARSE_GRAINED_H
#define HASH_SET_COARSE_GRAINED_H

#include <cassert>
#include <functional>
#include <iostream>
#include <mutex>
#include <vector>

#include "src/hash_set_base.h"

template <typename T>
class HashSetCoarseGrained : public HashSetBase<T> {
 public:
  /* We use a max here to protect against user giving 0 capacity.
  We can assert capacity > 0 */
  explicit HashSetCoarseGrained(size_t capacity)
      : table_(std::max<size_t>(capacity, 8)) {}

  bool Add(T x) final {
    /* Acquire global lock here. */
    std::scoped_lock<std::mutex> lock(mutex_);

    /* Now we add x only if it is not in the set already. */

    /* Find corresponding bucket for element x. */
    size_t bucketInd = std::hash<T>()(x) % table_.size();
    auto& bucket = table_[bucketInd];

    /* See if x is in bucket. */
    auto it = std::find(bucket.begin(), bucket.end(), x);
    if (it != bucket.end()) {
      /* x is in the set */
      return false;
    }
    /* x is not in the set */

    /* In this implementation, I check policy and resize BEFORE we add x to the
    set. This is a slight optimisation compared to the book which does policy
    and resize AFTER adding x. */

    /* Final size refers to the size of the set after the Add() has completed. */
    size_t final_size = set_size + 1;
    size_t current_capacity = table_.size();
    if (policy_with_lock(final_size, current_capacity)) {
      resize_with_lock(current_capacity);
    }

    size_t new_bucket_ind = std::hash<T>()(x) % table_.size();
    table_[new_bucket_ind].push_back(x);
    set_size = final_size;
    return true;
  }

  bool Remove(T x) final {
    /* Acquire global lock */
    std::scoped_lock lock(mutex_);

    if (table_.empty()) return false;

    /* Find bucket for x */
    const auto bucketInd = std::hash<T>()(x) % table_.size();
    auto& bucket = table_[bucketInd];

    /* Check if x is in the bucket */
    auto it = std::find(bucket.begin(), bucket.end(), x);
    if (it != bucket.end()) {
      /* x is in the table so we can remove. */
      bucket.erase(it);
      set_size -= 1;
      return true;
    }

    return false;
  }

  /* Both Contains() and Size() are read-only so they could benefit
  from a separate read_lock that allows concurrent reads when there are no
  writes. This would be beneficial as 90% of calls are contains(). But
  this goes against the spirit of having a single global lock so we did not
  implement this here. */

  [[nodiscard]] bool Contains(T x) final {
    /* Acquire global lock here. */
    std::scoped_lock<std::mutex> lock(mutex_);

    /* Find bucket for x */
    size_t myBucketInd = std::hash<T>()(x) % table_.size();
    const auto& bucket = table_[myBucketInd];

    if (std::find(bucket.begin(), bucket.end(), x) != bucket.end()) {
      /* Bucket contains x */
      return true;
    } else {
      /* Bucket does not contain x */
      return false;
    }
  }

  [[nodiscard]] size_t Size() const final {
    std::scoped_lock lock(mutex_);
    return set_size;
  }

 private:
  size_t set_size{0};
  std::vector<std::vector<T>> table_;
  mutable std::mutex mutex_;

  /* Precondition: Must be run by thread with the global lock.
  Given the number of set elements and capacity the
  function determines whether resizing should be done.

  DIFFERENCES WITH TEXTBOOK:
  1. We pass arguments into the policy function.

  We do this so that we can check if we need to resize the hashset
  BEFORE we add an element x into the set. This is a slight
  optimisation as we don't add x into the set then move it again
  for the resized set; instead we just add straight to resized set.
  */
  bool policy_with_lock(size_t num_elem_in_set, size_t set_capacity) {
    if (set_capacity == 0) return true;
    return num_elem_in_set / set_capacity > 4;
  }

  /* Precondition: Must be run by thread with the global lock.

  DIFFERENCES WITH TEXTBOOK:
  1. Omitted rechecking of table size.

  The textbook rechecks the table size in resize() to make sure
  the resize has not already been done. We do not need to worry
  about this for the coarse hashset. Only one thread can resize
  at any time due to the thread holding the scoped lock from
  Add().

   */
  void resize_with_lock(size_t current_capacity) {
    /* Since capacity > 0 we use this formula. */
    size_t new_capacity = 2 * current_capacity;

    /* Make a bigger table and make table_ point to it. */
    std::vector<std::vector<T>> new_table(new_capacity);
    std::hash<T> h{};
    for (auto& bucket : table_) {
      for (auto& x : bucket) {
        new_table[h(x) % new_capacity].push_back(std::move(x));
      }
    }

    table_.swap(new_table);
  }
};

#endif  // HASH_SET_COARSE_GRAINED_H
