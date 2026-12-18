# Copyright 2018 Google LLC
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

import importlib
import os
import shutil
import tempfile
import unittest
from unittest import mock

import google.auth
from google.oauth2 import service_account
from googlecloudprofiler import __version__ as version
from googlecloudprofiler import client
from googlecloudprofiler import pythonprofiler
import httplib2


class TestClient(unittest.TestCase):

  def setUp(self):
    self._client = client.Client()
    self._test_dir = tempfile.mkdtemp()
    self._test_period_ms = 10

  def tearDown(self):
    shutil.rmtree(self._test_dir)

  def test_default_auth(self):
    test_project_id = 'test-project-id'
    with mock.patch.object(
        google.auth, 'default', return_value=(None, test_project_id)
    ) as auth_default_mock:
      project_id = self._client.setup_auth()

      auth_default_mock.assert_called_with(
          scopes=['https://www.googleapis.com/auth/monitoring.write']
      )
      self.assertEqual(test_project_id, project_id)

  def test_default_auth_override_project_id(self):
    test_project_id = 'test-project-id'
    with mock.patch.object(
        google.auth, 'default', return_value=(None, 'credential_project_id')
    ) as auth_default_mock:
      project_id = self._client.setup_auth(project_id=test_project_id)

      auth_default_mock.assert_called_with(
          scopes=['https://www.googleapis.com/auth/monitoring.write']
      )
      self.assertEqual(test_project_id, project_id)

  def test_json_auth(self):
    with mock.patch.object(
        service_account.Credentials, 'from_service_account_file'
    ) as from_service_account_file_mock:
      json_file = tempfile.NamedTemporaryFile(dir=self._test_dir)
      json_project_id = 'json-project-id'
      with open(json_file.name, 'w') as f:
        f.write('{"project_id": "%s"}' % json_project_id)
      project_id = self._client.setup_auth(
          service_account_json_file=json_file.name
      )

      from_service_account_file_mock.assert_called_with(
          json_file.name,
          scopes=['https://www.googleapis.com/auth/monitoring.write'],
      )
      self.assertEqual(json_project_id, project_id)

  def test_json_auth_override_project_id(self):
    with mock.patch.object(
        service_account.Credentials, 'from_service_account_file'
    ) as from_service_account_file_mock:
      json_file = tempfile.NamedTemporaryFile(dir=self._test_dir)
      test_project_id = 'test-project-id'
      with open(json_file.name, 'w') as f:
        f.write('{"project_id": "json-project-id"}')
      project_id = self._client.setup_auth(
          project_id=test_project_id, service_account_json_file=json_file.name
      )

      from_service_account_file_mock.assert_called_with(
          json_file.name,
          scopes=['https://www.googleapis.com/auth/monitoring.write'],
      )
      self.assertEqual(test_project_id, project_id)

  def test_config_wall_profiling(self):
    with mock.patch('sys.version_info', (3, 6, 0, 0, 0)):
      self._client._profilers = {}
      self._client._config_wall_profiling(False, self._test_period_ms)
      self.assertIn('WALL', self._client._profilers)
      self.assertIsInstance(
          self._client._profilers['WALL'], pythonprofiler.WallProfiler
      )
      self._client._profilers = {}
      self._client._config_wall_profiling(True, self._test_period_ms)
      self.assertNotIn('WALL', self._client._profilers)

  def test_config_cpu_profiling(self):
    with mock.patch('sys.version_info', (3, 6, 0, 0, 0)):
      importlib.reload(client)
      self._client._profilers = {}
      self._client._config_cpu_profiling(True, self._test_period_ms)
      self.assertNotIn('CPU', self._client._profilers)
      from googlecloudprofiler import cpu_profiler  # pylint: disable=g-import-not-at-top

      self._client._profilers = {}
      self._client._config_cpu_profiling(False, self._test_period_ms)
      self.assertIn('CPU', self._client._profilers)
      self.assertIsInstance(
          self._client._profilers['CPU'], cpu_profiler.CPUProfiler
      )
    importlib.reload(client)

  def test_config_cpu_profiling_unsupported_reason(self):
    with mock.patch.object(
        client.cpu_profiler,
        'unsupported_reason',
        return_value='process_vm_readv blocked by seccomp',
    ), mock.patch.object(client.logger, 'error') as error_mock:
      self._client.config(
          project_id='project-id',
          service='service',
          service_version='service-version',
          disable_cpu_profiling=False,
          disable_wall_profiling=False,
          period_ms=self._test_period_ms,
          discovery_service_url=None,
      )
      self.assertNotIn('CPU', self._client._profilers)
      self.assertIn('WALL', self._client._profilers)
      error_mock.assert_called_once()
      self.assertIn('process_vm_readv blocked', error_mock.call_args[0][1])

  def test_config_cpu_profiling_disabled_skips_probe(self):
    with mock.patch.object(
        client.cpu_profiler, 'unsupported_reason'
    ) as probe_mock, mock.patch.object(client.logger, 'error') as error_mock:
      self._client.config(
          project_id='project-id',
          service='service',
          service_version='service-version',
          disable_cpu_profiling=True,
          disable_wall_profiling=False,
          period_ms=self._test_period_ms,
          discovery_service_url=None,
      )
      self.assertNotIn('CPU', self._client._profilers)
      self.assertIn('WALL', self._client._profilers)
      probe_mock.assert_not_called()
      error_mock.assert_not_called()

  def test_config_cpu_profiling_unsupported_and_wall_disabled(self):
    with mock.patch.object(
        client.cpu_profiler,
        'unsupported_reason',
        return_value='process_vm_readv blocked by seccomp',
    ), mock.patch.object(client.logger, 'error') as error_mock:
      with self.assertRaisesRegex(ValueError, 'No profiling mode is enabled'):
        self._client.config(
            project_id='project-id',
            service='service',
            service_version='service-version',
            disable_cpu_profiling=False,
            disable_wall_profiling=True,
            period_ms=self._test_period_ms,
            discovery_service_url=None,
        )
      error_mock.assert_called_once()
      self.assertIn('process_vm_readv blocked', error_mock.call_args[0][1])

  def test_config_period_sec(self):
    with mock.patch('sys.version_info', (3, 6, 0, 0, 0)):
      self._client.config(
          'project-id',
          'service',
          'service-version',
          False,
          False,
          self._test_period_ms,
          None,
      )

      self.assertAlmostEqual(self._client._profilers['WALL']._period_sec, 0.01)

  def test_config_project_id(self):
    with mock.patch.object(
        client, 'retrieve_gce_metadata', return_value='gce-project-id'
    ):
      self._client.config(
          'project-id',
          'service',
          'service-version',
          False,
          False,
          self._test_period_ms,
          None,
      )

      self.assertEqual(self._client._deployment['projectId'], 'project-id')

  def test_config_gce_project_id(self):
    with mock.patch.object(
        client, 'retrieve_gce_metadata', return_value='gce-project-id'
    ):
      self._client.config(
          None,
          'service',
          'service-version',
          False,
          False,
          self._test_period_ms,
          None,
      )

      self.assertEqual(self._client._deployment['projectId'], 'gce-project-id')

  def test_config_no_project_id(self):
    with mock.patch.object(client, 'retrieve_gce_metadata', return_value=None):
      with self.assertRaises(ValueError):
        self._client.config(
            None,
            'service',
            'service-version',
            False,
            False,
            self._test_period_ms,
            None,
        )

  def test_config_service(self):
    self._client.config(
        'project-id',
        'service',
        'service-version',
        False,
        False,
        self._test_period_ms,
        None,
    )
    self.assertEqual(self._client._deployment['target'], 'service')

    self._client.config(
        'project-id',
        '0service',
        'service-version',
        False,
        False,
        self._test_period_ms,
        None,
    )
    self.assertEqual(self._client._deployment['target'], '0service')

  def test_config_invalid_service_name(self):
    with self.assertRaises(ValueError):
      self._client.config(
          'project-id',
          'service$',
          'service-version',
          False,
          False,
          self._test_period_ms,
          None,
      )
    with self.assertRaises(ValueError):
      self._client.config(
          'project-id',
          'a' * 256,
          'service-version',
          False,
          False,
          self._test_period_ms,
          None,
      )

  def test_config_gae_service(self):
    with mock.patch.object(
        os.environ,
        'get',
        side_effect=(lambda v: 'gae-service' if v == 'GAE_SERVICE' else None),
    ):
      self._client.config(
          'project-id', None, None, False, False, self._test_period_ms, None
      )

      self.assertEqual(self._client._deployment['target'], 'gae-service')

  def test_config_k_service(self):
    with mock.patch.object(
        os.environ,
        'get',
        side_effect=(lambda v: 'k-service' if v == 'K_SERVICE' else None),
    ):
      self._client.config(
          'project-id', None, None, False, False, self._test_period_ms, None
      )

      self.assertEqual(self._client._deployment['target'], 'k-service')

  def test_config_no_service(self):
    with mock.patch.object(os.environ, 'get', return_value=None):
      with self.assertRaises(ValueError):
        self._client.config(
            'project-id',
            None,
            'service-version',
            False,
            False,
            self._test_period_ms,
            None,
        )

  def test_config_zone(self):
    with mock.patch.object(
        client, 'retrieve_gce_metadata', return_value='test-zone'
    ):
      self._client.config(
          'project-id',
          'service',
          'service-version',
          False,
          False,
          self._test_period_ms,
          None,
      )

      self.assertEqual(self._client._deployment['labels']['zone'], 'test-zone')

  def test_config_no_zone(self):
    with mock.patch.object(client, 'retrieve_gce_metadata', return_value=None):
      self._client.config(
          'project-id',
          'service',
          'service-version',
          False,
          False,
          self._test_period_ms,
          None,
      )

      self.assertNotIn('zone', self._client._deployment['labels'])

  def test_config_service_version(self):
    with mock.patch.object(os.environ, 'get', return_value='gae-version'):
      self._client.config(
          'project-id',
          'service',
          'service-version',
          False,
          False,
          self._test_period_ms,
          None,
      )

      self.assertEqual(
          self._client._deployment['labels']['version'], 'service-version'
      )

  def test_config_gae_service_version(self):
    with mock.patch.object(
        os.environ,
        'get',
        side_effect=(lambda v: 'gae-version' if v == 'GAE_VERSION' else None),
    ):
      self._client.config(
          'project-id',
          'service',
          None,
          False,
          False,
          self._test_period_ms,
          None,
      )

      self.assertEqual(
          self._client._deployment['labels']['version'], 'gae-version'
      )

  def test_config_k_revision(self):
    with mock.patch.object(
        os.environ,
        'get',
        side_effect=(lambda v: 'k-revision' if v == 'K_REVISION' else None),
    ):
      self._client.config(
          'project-id',
          'service',
          None,
          False,
          False,
          self._test_period_ms,
          None,
      )

      self.assertEqual(
          self._client._deployment['labels']['version'], 'k-revision'
      )

  def test_config_no_service_version(self):
    with mock.patch.object(os.environ, 'get', return_value=None):
      self._client.config(
          'project-id',
          'service',
          None,
          False,
          False,
          self._test_period_ms,
          None,
      )

      self.assertNotIn('version', self._client._deployment['labels'])

  def test_config_language(self):
    self._client.config(
        'project-id',
        'service',
        'service-version',
        False,
        False,
        self._test_period_ms,
        None,
    )

    self.assertEqual(self._client._deployment['labels']['language'], 'python')

  def test_config_instance(self):
    with mock.patch.object(
        client, 'retrieve_gce_metadata', return_value='test-instance'
    ):
      self._client.config(
          'project-id',
          'service',
          'service-version',
          False,
          False,
          self._test_period_ms,
          None,
      )

      self.assertEqual(
          self._client._profile_labels['instance'], 'test-instance'
      )

  def test_config_no_instance(self):
    with mock.patch.object(client, 'retrieve_gce_metadata', return_value=None):
      self._client.config(
          'project-id',
          'service',
          'service-version',
          False,
          False,
          self._test_period_ms,
          None,
      )

      self.assertNotIn('instance', self._client._profile_labels)


class TestProfilerHttpRequest(unittest.TestCase):

  def test_constructor_no_headers(self):
    profile_request = client.ProfilerHttpRequest(
        httplib2.Http(), lambda resp: None, ''
    )
    self.assertEqual(
        profile_request.headers['x-goog-api-client'],
        'gccl/' + version.__version__,
    )
    self.assertEqual(
        profile_request.headers['user-agent'],
        'gcloud-python-profiler/' + version.__version__,
    )

  def test_constructor_with_headers(self):
    profile_request = client.ProfilerHttpRequest(
        httplib2.Http(),
        lambda resp: None,
        '',
        headers={
            'x-goog-api-client': 'gdcl/1.2.3 gl-python/3.3.3',
            'user-agent': 'gzip(gfe)',
        },
    )
    self.assertEqual(
        profile_request.headers['x-goog-api-client'],
        'gdcl/1.2.3 gl-python/3.3.3 gccl/' + version.__version__,
    )
    self.assertEqual(
        profile_request.headers['user-agent'],
        'gzip(gfe) gcloud-python-profiler/' + version.__version__,
    )


if __name__ == '__main__':
  unittest.main()
