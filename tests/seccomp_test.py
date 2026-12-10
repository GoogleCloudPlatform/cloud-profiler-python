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
"""Seccomp startup probe tests for the CPU profiler."""

import errno
import logging
import subprocess
import sys
import unittest

from googlecloudprofiler import client

if sys.platform.startswith('linux'):
  from googlecloudprofiler import cpu_profiler
  from tests import _profiler_test


def _run_seccomp_probe():
  """Installs a seccomp filter blocking process_vm_readv and verifies fallback."""
  _profiler_test.block_process_vm_readv()

  reason = cpu_profiler.unsupported_reason()
  assert (
      reason
      and 'process_vm_readv' in reason
      and f'errno={errno.EPERM}' in reason
  ), f'Unexpected reason: {reason!r}'

  records = []

  class _LogCaptureHandler(logging.Handler):

    def emit(self, record):
      records.append(record)

  client.retrieve_gce_metadata = lambda _: None
  client.logger.addHandler(_LogCaptureHandler())
  c = client.Client()
  c.config(
      project_id='proj',
      service='svc',
      service_version='1.0',
      disable_cpu_profiling=False,
      disable_wall_profiling=False,
      period_ms=10,
      discovery_service_url=None,
  )
  assert 'CPU' not in c._profilers, f'CPU should be disabled: {c._profilers}'
  assert 'WALL' in c._profilers, f'WALL should stay enabled: {c._profilers}'
  assert any(
      r.levelno >= logging.ERROR and 'process_vm_readv' in r.getMessage()
      for r in records
  ), records
  print('SECCOMP_DISABLE_OK')


class TestSeccompProbe(unittest.TestCase):

  @unittest.skipUnless(
      sys.platform.startswith('linux'),
      'Seccomp test requires Linux',
  )
  def test_seccomp_blocks_process_vm_readv(self):
    """Verifies CPU profiling degrades gracefully if process_vm_readv is blocked.

    Older container runtimes (Docker < 23.0, containerd < 1.7) and restrictive
    custom seccomp profiles block process_vm_readv with EPERM. Without the
    startup probe, SafeRead would silently fail on every sample and produce
    empty / 100% [Unknown] CPU profiles; this verifies we instead log an error
    and disable CPU profiling while keeping wall profiling active.
    """
    result = subprocess.run(
        [
            sys.executable,
            '-c',
            'from tests.seccomp_test import _run_seccomp_probe; '
            '_run_seccomp_probe()',
        ],
        capture_output=True,
        text=True,
        timeout=30,
        check=False,
    )
    self.assertEqual(
        result.returncode,
        0,
        f'Subprocess failed (rc={result.returncode}):\n'
        f'STDOUT:\n{result.stdout}\nSTDERR:\n{result.stderr}',
    )
    self.assertIn('SECCOMP_DISABLE_OK', result.stdout)


if __name__ == '__main__':
  unittest.main()
