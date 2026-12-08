# Copyright 2026 Google LLC
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#    https://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
"""Frame-churn stress tests and line-number accuracy tests for CPUProfiler.

Exercises the SIGPROF frame walker under high-frequency (1ms) sampling during
rapid asyncio coroutine and generator creation/teardown, and verifies deferred
report-time line-number resolution.
"""

import asyncio
import inspect
import threading
import unittest

from googlecloudprofiler import cpu_profiler


def _hot_line_target(stop_event):
  total = 0
  while not stop_event.is_set():
    for i in range(10000):
      total += i * i
  return total


class TestStressAndAccuracy(unittest.TestCase):

  def test_asyncio_frame_churn(self):
    """High-frequency SIGPROF under rapid asyncio task churn does not crash."""
    stop = threading.Event()

    async def leaf(n):
      return n + 1

    async def driver():
      while not stop.is_set():
        tasks = [asyncio.create_task(leaf(i)) for i in range(50)]
        await asyncio.gather(*tasks)

    def run_loop():
      asyncio.run(driver())

    worker = threading.Thread(target=run_loop)
    worker.start()
    try:
      profiler = cpu_profiler.CPUProfiler(period_ms=1)
      traces = profiler._profile(1 * 1000 * 1000 * 1000)
    finally:
      stop.set()
      worker.join(timeout=5)

    self.assertTrue(traces)
    self.assertFalse(worker.is_alive())
    sampled_funcs = {name for trace in traces for name, _, _ in trace}
    self.assertTrue(
        sampled_funcs & {'driver', 'leaf', 'run_loop'},
        f'Expected real asyncio frames in traces, got: {sampled_funcs}',
    )

  def test_generator_teardown_churn(self):
    """Rapid generator creation/teardown under 1ms SIGPROF does not crash."""
    stop = threading.Event()

    def tiny_gen(depth):
      if depth > 0:
        yield from tiny_gen(depth - 1)
      yield depth

    def run_gens():
      while not stop.is_set():
        g = tiny_gen(12)
        next(g)
        g.close()

    worker = threading.Thread(target=run_gens)
    worker.start()
    try:
      profiler = cpu_profiler.CPUProfiler(period_ms=1)
      traces = profiler._profile(1 * 1000 * 1000 * 1000)
    finally:
      stop.set()
      worker.join(timeout=5)

    self.assertTrue(traces)
    self.assertFalse(worker.is_alive())
    sampled_funcs = {name for trace in traces for name, _, _ in trace}
    self.assertTrue(
        sampled_funcs & {'tiny_gen', 'run_gens'},
        f'Expected real generator frames in traces, got: {sampled_funcs}',
    )

  def test_line_number_accuracy(self):
    """Deferred line resolution reports accurate lines within hot functions."""
    lines, start_line = inspect.getsourcelines(_hot_line_target)
    end_line = start_line + len(lines) - 1

    stop = threading.Event()
    worker = threading.Thread(target=_hot_line_target, args=(stop,))
    worker.start()
    try:
      profiler = cpu_profiler.CPUProfiler(period_ms=5)
      traces = profiler._profile(1 * 1000 * 1000 * 1000)
    finally:
      stop.set()
      worker.join(timeout=5)

    matched_lines = set()
    for trace in traces:
      for name, _, lineno in trace:
        if name == '_hot_line_target':
          matched_lines.add(lineno)

    self.assertFalse(worker.is_alive())
    self.assertTrue(matched_lines, 'Expected samples inside _hot_line_target')
    for lineno in matched_lines:
      self.assertGreaterEqual(lineno, start_line)
      self.assertLessEqual(lineno, end_line)
    # `total += i * i` is at start_line + 4; asserting it catches 2x byte-offset
    # vs instruction-index regressions.
    self.assertIn(
        start_line + 4,
        matched_lines,
        f'Expected hot loop line {start_line + 4}, got: {matched_lines}',
    )


if __name__ == '__main__':
  unittest.main()
