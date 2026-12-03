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
"""Builds C++ test extensions in-place for running Linux OSS unit tests."""

import os
from setuptools import Extension
from setuptools import setup

ext_modules = [
    Extension(
        'tests._profiler_test',
        sources=[
            'tests/src/_profiler_test.cc',
            'googlecloudprofiler/src/clock.cc',
            'googlecloudprofiler/src/log.cc',
            'googlecloudprofiler/src/populate_frames.cc',
            'googlecloudprofiler/src/profiler.cc',
            'googlecloudprofiler/src/stacktraces.cc',
        ],
        include_dirs=['googlecloudprofiler/src'],
        language='c++',
        extra_compile_args=['-std=c++11', '-pthread'],
        extra_link_args=['-std=c++11', '-pthread'],
    ),
    Extension(
        'tests._bench',
        sources=['tests/src/_bench.cc'],
        language='c++',
        extra_compile_args=['-std=c++11', '-pthread'],
        extra_link_args=['-std=c++11', '-pthread'],
    ),
]


def main():
  os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
  setup(
      name='google-cloud-profiler-tests',
      packages=[],
      ext_modules=ext_modules,
  )


if __name__ == '__main__':
  main()
