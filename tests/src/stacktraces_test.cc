// Copyright 2018 Google LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "stacktraces.h"

#include <time.h>

#include <cstdint>
#include <thread>  // NOLINT
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

void AddTraces(const std::vector<CallFrame> &v, int64_t count,
               AsyncSafeTraceMultiset *set) {
  std::vector<CallFrame> vcopy(v);
  for (int i = 0; i < count; i++) {
    vcopy.push_back(CallFrame{i, reinterpret_cast<PyCodeObject *>(i)});
    CallTrace trace = {static_cast<int>(vcopy.size()), vcopy.data()};
    set->Add(&trace);
    vcopy.pop_back();
  }
}

void AccumulateSamples(AsyncSafeTraceMultiset *set, int64_t *total,
                       int64_t *entries) {
  TraceMultiset to;
  HarvestSamples(set, &to);
  int64_t total_acc = 0, entries_acc = 0;
  for (const auto &trace : to) {
    total_acc += trace.second;
    ++entries_acc;
  }
  *total += total_acc;
  *entries += entries_acc;
}

TEST(StackTracesTest, SingleThreadedTest) {
  static AsyncSafeTraceMultiset set;
  int64_t num_traces = set.MaxEntries();

  // Check that no traces are lost up to MaxTraces
  AddTraces(std::vector<CallFrame>(), num_traces, &set);
  int64_t count = 0, entries = 0;
  AccumulateSamples(&set, &count, &entries);
  ASSERT_EQ(count, num_traces);
}

TEST(StackTracesTest, SingleThreadedOverflowTest) {
  static AsyncSafeTraceMultiset set;
  int64_t num_traces = set.MaxEntries();

  // Check that all traces are lost past MaxTraces
  int64_t count = 0, entries = 0;
  AddTraces(std::vector<CallFrame>(), 2 * num_traces, &set);
  AccumulateSamples(&set, &count, &entries);
  ASSERT_EQ(count, num_traces);
}

class TraceGenerator {
 public:
  TraceGenerator(int64_t num_traces, std::vector<CallFrame> frames,
                 AsyncSafeTraceMultiset* set)
      : set_(set), num_traces_(num_traces), frames_(std::move(frames)) {}

  TraceGenerator(int64_t num_traces, AsyncSafeTraceMultiset* set)
      : set_(set), num_traces_(num_traces) {}

  ~TraceGenerator() {
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  // This type is neither copyable nor movable.
  TraceGenerator(const TraceGenerator &) = delete;
  TraceGenerator &operator=(const TraceGenerator &) = delete;

  void Start() {
    thread_ = std::thread([this]() { AddTraces(frames_, num_traces_, set_); });
  }

  void Join() { thread_.join(); }

 private:
  AsyncSafeTraceMultiset *set_;
  int64_t num_traces_;
  std::vector<CallFrame> frames_;
  std::thread thread_;
};

TEST(StackTracesTest, TwoThreadedTest) {
  static AsyncSafeTraceMultiset set;
  int64_t num_traces = set.MaxEntries();

  // Have two threads populate concurrently.
  // Use only num_traces/2 per thread to ensure no
  // traces are lost.

  // Extract samples concurrently with update
  TraceGenerator t(num_traces / 2, &set);
  t.Start();
  int64_t count = 0, entries = 0;
  AccumulateSamples(&set, &count, &entries);
  AddTraces(std::vector<CallFrame>(), num_traces / 2, &set);
  AccumulateSamples(&set, &count, &entries);
  t.Join();
  AccumulateSamples(&set, &count, &entries);

  ASSERT_EQ(num_traces, count);
}

TEST(StackTracesTest, FourThreadedTest) {
  static AsyncSafeTraceMultiset set;
  int64_t num_traces = set.MaxEntries();

  // Have four threads populate concurrently.
  // Use only num_traces/4 per thread to ensure no
  // traces are lost.
  TraceGenerator t1(num_traces / 4, &set);
  TraceGenerator t2(num_traces / 4, &set);
  TraceGenerator t3(num_traces / 4, &set);
  TraceGenerator t4(num_traces / 4, &set);

  t1.Start();
  t2.Start();
  t3.Start();
  t4.Start();

  t1.Join();
  t2.Join();
  t3.Join();
  t4.Join();
  int64_t count = 0, entries = 0;
  AccumulateSamples(&set, &count, &entries);

  EXPECT_EQ(num_traces, count);
  EXPECT_EQ(num_traces / 4, entries);
}

TEST(StackTracesTest, FourThreadedHarvestTest) {
  static AsyncSafeTraceMultiset set;
  TraceMultiset harvested;
  int64_t num_traces = set.MaxEntries();
  int64_t harvest_count = 0;
  // Have four threads populate concurrently.
  // Use only num_traces/4 per thread to ensure no
  // traces are lost.
  TraceGenerator t1(num_traces / 4,
                    {CallFrame{1, reinterpret_cast<PyCodeObject *>(1000)}},
                    &set);
  TraceGenerator t2(num_traces / 4,
                    {CallFrame{2, reinterpret_cast<PyCodeObject *>(1000)}},
                    &set);
  TraceGenerator t3(num_traces / 4,
                    {CallFrame{1, reinterpret_cast<PyCodeObject *>(1000)}},
                    &set);
  TraceGenerator t4(num_traces / 4,
                    {CallFrame{2, reinterpret_cast<PyCodeObject *>(1000)}},
                    &set);

  // Harvest the asyn set concurrently with the threads populating it.
  t1.Start();
  t2.Start();
  t3.Start();
  harvest_count += HarvestSamples(&set, &harvested);
  t4.Start();
  harvest_count += HarvestSamples(&set, &harvested);
  t1.Join();
  t2.Join();
  t3.Join();
  t4.Join();
  harvest_count += HarvestSamples(&set, &harvested);

  int count = 0;
  for (const auto &i : harvested) {
    EXPECT_EQ(i.second, uint64_t{2});
    ++count;
  }
  EXPECT_EQ(count, num_traces / 2);
  EXPECT_GE(harvest_count, num_traces / 2);
  EXPECT_LE(harvest_count, num_traces);
}

TEST(StackTracesTest, MediumRaceTest) {
  static AsyncSafeTraceMultiset set;
  TraceMultiset harvested;
  int64_t num_traces = 100 * set.MaxEntries();
  int64_t harvest_count = 0;

  struct timespec sleeptime = {0, 100 * 1000 * 1000};  // 100ms

  // Have two threads populate concurrently with a large number of
  // traces.
  TraceGenerator t2(
      num_traces, {CallFrame{1, reinterpret_cast<PyCodeObject *>(1000)}}, &set);
  TraceGenerator t1(
      num_traces, {CallFrame{2, reinterpret_cast<PyCodeObject *>(1000)}}, &set);

  // Harvest the asyn set concurrently with the threads populating it.
  t1.Start();
  t2.Start();

  for (;;) {
    nanosleep(&sleeptime, nullptr);
    int64_t h = HarvestSamples(&set, &harvested);
    harvest_count += h;
    if (h == 0) break;
  }

  t1.Join();
  t2.Join();

  // We expect many traces to be discarded as the table gets full.
  // Expect at least one trace per entry.
  EXPECT_GE(harvest_count, set.MaxEntries());
  EXPECT_LE(harvest_count, num_traces * 2);
}

}  // namespace
