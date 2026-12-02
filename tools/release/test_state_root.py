#!/usr/bin/env python3
"""Synthetic writable-root checks. No game, toolchain, GPU, Proton or network.

GOLDEN was captured BEFORE implementation from main f8f7d041 launch.py (also
unchanged at the base commit 5b32e185), with sys.platform=win32 and Windows known
folders disabled. Paths and command bytes are fixed; only the release script's
location is normalized. Native Linux tests run with an isolated HOME.
"""
import contextlib
import io
import json
import os
import posixpath
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile
from unittest.mock import patch

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import launch as la
import firstrun as fr
import shaders

GOLDEN = {'windows': {'portable': False,
             'environ': {'APPDATA': '/roaming', 'LOCALAPPDATA': '/local'},
             'data': '/roaming/Project Helghast',
             'cache': '/local/Project Helghast',
             'vfs': '/install/vfs',
             'argv': ['/install/build/kz3.exe', '/update/USRDIR/EBOOT.elf'],
             'cwd': '/roaming/Project Helghast',
             'added': {'PS3_VFS_ROOT': '/install/vfs',
                       'PS3_EDAT_CACHE': '/install/build/cache/edat',
                       'RSX_SHADER_CACHE_DIR': '/local/Project Helghast/cache/shaders',
                       'KZ3_UPDATE_DIR': '/update/USRDIR',
                       'KZ3_INSTALL_DIR': '/install',
                       'KZ3_KEYBINDS': '/roaming/Project Helghast/keybinds.ini'},
             'ini': {'eboot': '/update/USRDIR/EBOOT.elf',
                     'vfs_root': '../vfs',
                     'cache_root': '',
                     'update_dir': '/update/USRDIR',
                     'hdd0_root': '',
                     'edat_cache': 'cache/edat',
                     'shader_cache': '/local/Project Helghast/cache/shaders',
                     'data_dir': '/roaming/Project Helghast'},
             'command': ['python',
                         '<release>/firstrun.py',
                         '--root',
                         '/install',
                         '--log-dir',
                         '/install',
                         '--log-name',
                         'Project-Helghast-firstrun.log',
                         '--bar',
                         '--dump',
                         '/dump',
                         '--update',
                         '/update',
                         '--eboot',
                         '/update/USRDIR/EBOOT.elf']},
 'portable': {'portable': True,
              'environ': {'APPDATA': '/roaming', 'LOCALAPPDATA': '/local'},
              'data': '/install',
              'cache': '/install',
              'vfs': '/install/vfs',
              'argv': ['/install/build/kz3.exe', '/update/USRDIR/EBOOT.elf'],
              'cwd': '/install',
              'added': {'PS3_VFS_ROOT': '/install/vfs',
                        'PS3_EDAT_CACHE': '/install/build/cache/edat',
                        'RSX_SHADER_CACHE_DIR': '/install/cache/shaders',
                        'KZ3_UPDATE_DIR': '/update/USRDIR',
                        'KZ3_INSTALL_DIR': '/install',
                        'KZ3_KEYBINDS': '/install/keybinds.ini'},
              'ini': {'eboot': '/update/USRDIR/EBOOT.elf',
                      'vfs_root': '../vfs',
                      'cache_root': '',
                      'update_dir': '/update/USRDIR',
                      'hdd0_root': '',
                      'edat_cache': 'cache/edat',
                      'shader_cache': '../cache/shaders',
                      'data_dir': '..'},
              'command': ['python',
                          '<release>/firstrun.py',
                          '--root',
                          '/install',
                          '--log-dir',
                          '/install',
                          '--log-name',
                          'Project-Helghast-firstrun.log',
                          '--bar',
                          '--dump',
                          '/dump',
                          '--update',
                          '/update',
                          '--eboot',
                          '/update/USRDIR/EBOOT.elf']},
 'missing-appdata': {'portable': False,
                     'environ': {},
                     'data': '/install',
                     'cache': '/install',
                     'vfs': '/install/vfs',
                     'argv': ['/install/build/kz3.exe', '/update/USRDIR/EBOOT.elf'],
                     'cwd': '/install',
                     'added': {'PS3_VFS_ROOT': '/install/vfs',
                               'PS3_EDAT_CACHE': '/install/build/cache/edat',
                               'RSX_SHADER_CACHE_DIR': '/install/cache/shaders',
                               'KZ3_UPDATE_DIR': '/update/USRDIR',
                               'KZ3_INSTALL_DIR': '/install',
                               'KZ3_KEYBINDS': '/install/keybinds.ini'},
                     'ini': {'eboot': '/update/USRDIR/EBOOT.elf',
                             'vfs_root': '../vfs',
                             'cache_root': '',
                             'update_dir': '/update/USRDIR',
                             'hdd0_root': '',
                             'edat_cache': 'cache/edat',
                             'shader_cache': '../cache/shaders',
                             'data_dir': '..'},
                     'command': ['python',
                                 '<release>/firstrun.py',
                                 '--root',
                                 '/install',
                                 '--log-dir',
                                 '/install',
                                 '--log-name',
                                 'Project-Helghast-firstrun.log',
                                 '--bar',
                                 '--dump',
                                 '/dump',
                                 '--update',
                                 '/update',
                                 '--eboot',
                                 '/update/USRDIR/EBOOT.elf']},
 'recomplauncher': {'portable': False,
                    'environ': {'RECOMPLAUNCHER': '1',
                                'RECOMPLAUNCHER_DATA': '/recompdata',
                                'APPDATA': '/roaming',
                                'LOCALAPPDATA': '/local'},
                    'data': '/recompdata',
                    'cache': '/recompdata',
                    'vfs': '/install/vfs',
                    'argv': ['/install/build/kz3.exe', '/update/USRDIR/EBOOT.elf'],
                    'cwd': '/recompdata',
                    'added': {'PS3_VFS_ROOT': '/install/vfs',
                              'PS3_EDAT_CACHE': '/install/build/cache/edat',
                              'RSX_SHADER_CACHE_DIR': '/recompdata/cache/shaders',
                              'KZ3_UPDATE_DIR': '/update/USRDIR',
                              'KZ3_INSTALL_DIR': '/install',
                              'KZ3_NET_CONFIG': '/recompdata/online.ini',
                              'KZ3_SHARED_DIR': '/recompdata/shared',
                              'KZ3_KEYBINDS': '/recompdata/keybinds.ini'},
                    'ini': {'eboot': '/update/USRDIR/EBOOT.elf',
                            'vfs_root': '../vfs',
                            'cache_root': '',
                            'update_dir': '/update/USRDIR',
                            'hdd0_root': '',
                            'edat_cache': 'cache/edat',
                            'shader_cache': '/recompdata/cache/shaders',
                            'data_dir': '/recompdata'},
                    'command': ['python',
                                '<release>/firstrun.py',
                                '--root',
                                '/install',
                                '--log-dir',
                                '/install',
                                '--log-name',
                                'Project-Helghast-firstrun.log',
                                '--bar',
                                '--dump',
                                '/dump',
                                '--update',
                                '/update',
                                '--eboot',
                                '/update/USRDIR/EBOOT.elf']},
 'recomplauncher-portable': {'portable': True,
                             'environ': {'RECOMPLAUNCHER': '1', 'RECOMPLAUNCHER_DATA': '/recompdata'},
                             'data': '/recompdata',
                             'cache': '/recompdata',
                             'vfs': '/install/vfs',
                             'argv': ['/install/build/kz3.exe', '/update/USRDIR/EBOOT.elf'],
                             'cwd': '/recompdata',
                             'added': {'PS3_VFS_ROOT': '/install/vfs',
                                       'PS3_EDAT_CACHE': '/install/build/cache/edat',
                                       'RSX_SHADER_CACHE_DIR': '/recompdata/cache/shaders',
                                       'KZ3_UPDATE_DIR': '/update/USRDIR',
                                       'KZ3_INSTALL_DIR': '/install',
                                       'KZ3_NET_CONFIG': '/recompdata/online.ini',
                                       'KZ3_SHARED_DIR': '/recompdata/shared',
                                       'KZ3_KEYBINDS': '/recompdata/keybinds.ini'},
                             'ini': {'eboot': '/update/USRDIR/EBOOT.elf',
                                     'vfs_root': '../vfs',
                                     'cache_root': '',
                                     'update_dir': '/update/USRDIR',
                                     'hdd0_root': '',
                                     'edat_cache': 'cache/edat',
                                     'shader_cache': '/recompdata/cache/shaders',
                                     'data_dir': '/recompdata'},
                             'command': ['python',
                                         '<release>/firstrun.py',
                                         '--root',
                                         '/install',
                                         '--log-dir',
                                         '/install',
                                         '--log-name',
                                         'Project-Helghast-firstrun.log',
                                         '--bar',
                                         '--dump',
                                         '/dump',
                                         '--update',
                                         '/update',
                                         '--eboot',
                                         '/update/USRDIR/EBOOT.elf']}}


class NoPrompt:
    def ask(self, text):
        raise AssertionError('Unexpected prompt: ' + text)

    def info(self, text):
        raise AssertionError('Unexpected message: ' + text)


class StateRoot(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='kz3-state-root-')
        self.addCleanup(self.tmp.cleanup)
        self.base = Path(self.tmp.name)
        self.install = self.base / 'read-only install'
        self.install.mkdir()
        self.root = str(self.install)
        self.env = {'HOME': str(self.base / 'home'), 'PATH': os.environ.get('PATH', '')}
        self.enter(patch.dict(os.environ, self.env, clear=True))
        self.enter(patch.object(la, 'on_linux', return_value=True))
        self.enter(patch.object(la, 'known_folder', return_value=''))
        self.data = self.base / 'home/.local/share/project-helghast'
        self.config = self.base / 'home/.config/project-helghast'
        self.cache = self.base / 'home/.cache/project-helghast'

    def enter(self, manager):
        value = manager.__enter__()
        self.addCleanup(manager.__exit__, None, None, None)
        return value

    def write(self, path, text='fixture'):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def layout(self, data=None, config=None, cache=None, portable=False):
        data, config, cache = data or self.data, config or self.config, cache or self.cache
        self.assertEqual(la.state_root(self.root, portable), str(data))
        self.assertEqual(la.build_dir(self.root, portable), str(data / 'build'))
        self.assertEqual(la.vfs_root(self.root, portable), str(data / 'vfs'))
        self.assertEqual(la.data_dir(self.root, portable, dict(os.environ)), str(data))
        self.assertEqual(la.game_ini_path(self.root, portable=portable), str(config / 'kz3.ini'))
        self.assertEqual(la.install_ini_path(self.root, portable), str(config / 'kz3-install.ini'))
        self.assertEqual(la.shader_dir(la.cache_dir(self.root, portable, dict(os.environ))), str(cache / 'cache/shaders'))

    def test_windows_golden(self):
        paths = {'dump': '/dump', 'update': '/update', 'eboot': '/update/USRDIR/EBOOT.elf'}
        # The captured paths use POSIX syntax. path_under also reads os.sep directly.
        with patch.object(la.sys, 'platform', 'win32'), patch.object(la, 'on_linux', return_value=False), \
                patch.object(os, 'path', posixpath), patch.object(os, 'sep', posixpath.sep), \
                patch.object(la, 'HERE', '/release'):
            for name, row in GOLDEN.items():
                with self.subTest(name=name):
                    portable, env = row['portable'], row['environ']
                    argv, cwd, _, added = la.game_env('/install', paths, portable, env)
                    ini = la.game_ini('/install', paths, portable, env)
                    command = la.firstrun_cmd('/install', 'resume', paths, portable, 'python', environ=env)
                    command[1] = '<release>/' + os.path.basename(command[1])
                    actual = dict(portable=portable, environ=env, data=la.data_dir('/install', portable, env),
                                  cache=la.cache_dir('/install', portable, env), vfs=la.vfs_root('/install', portable, env),
                                  argv=argv, cwd=cwd, added=added, ini={k: ini[k] for k in row['ini']}, command=command)
                    self.assertEqual(actual, row)
                    self.assertEqual(la.game_ini_path('/install', portable=portable, environ=env), '/install/build/kz3.ini')
                    self.assertEqual(la.install_ini_path('/install', portable, env), '/install/kz3-install.ini')
                    self.assertNotIn('KZ3_CONFIG_DIR', added)

    def test_recomplauncher_on_linux(self):
        data = self.base / 'recompdata'
        env = {'RECOMPLAUNCHER': '1', 'RECOMPLAUNCHER_DATA': str(data), 'HOME': str(self.base)}
        for portable in (False, True):
            argv, cwd, _, added = la.game_env(self.root, {'eboot': '/fake.elf'}, portable, env)
            self.assertEqual(argv[0], str(self.install / 'build/kz3.exe'))
            self.assertEqual(cwd, str(data))
            self.assertEqual(la.vfs_root(self.root, portable, env), str(self.install / 'vfs'))
            self.assertEqual(added['KZ3_KEYBINDS'], str(data / 'keybinds.ini'))
            self.assertEqual(added['KZ3_NET_CONFIG'], str(data / 'online.ini'))
            self.assertEqual(added['RSX_SHADER_CACHE_DIR'], str(data / 'cache/shaders'))
            self.assertNotIn('KZ3_CONFIG_DIR', added)
        # RECOMPLAUNCHER=1 with missing/relative {data} still keeps the historical fallback.
        for value in ('', 'relative'):
            env['RECOMPLAUNCHER_DATA'] = value
            self.assertEqual(la.state_root(self.root, False, env), self.root)
            self.assertEqual(la.data_dir(self.root, False, env), self.root)

    def test_legacy_custom_build_and_import_paths(self):
        # Baseline game_env ignores custom build for argv/EDAT; it uses it only for stamp/INI reads.
        with patch.object(la, 'on_linux', return_value=False):
            env = {'APPDATA': str(self.base / 'environment')}
            argv, _, _, added = la.game_env(self.root, {'eboot': '/fake.elf'}, False, env, build=str(self.base / 'custom'))
            self.assertEqual(argv[0], str(self.install / 'build/kz3.exe'))
            self.assertEqual(added['PS3_EDAT_CACHE'], str(self.install / 'build/cache/edat'))
            custom = self.base / 'custom'
            self.write(custom / 'paths.json', json.dumps({'dump': 'game/disc'}))
            self.assertEqual(la.load_paths(self.root, str(custom))['dump'], str(self.base / 'game/disc'))
            with patch.dict(os.environ, env, clear=True), patch.object(la, 'known_folder', return_value='/known-folder'):
                args = type('Args', (), {'portable': False})()
                self.assertEqual(fr._save_root(args, self.root), str(self.base / 'environment' / la.SAVE_FOLDER))
            env.update(RECOMPLAUNCHER='1', RECOMPLAUNCHER_DATA='/recompdata')
            self.assertEqual(la.state_root(self.root, False, env, 'import'), str(self.base / 'environment' / la.SAVE_FOLDER))

    def test_linux_switch_data_moves_config_and_rolls_back_conflicts(self):
        self.write(self.data / 'gamedata/save', 'synthetic save')
        self.write(self.config / 'display.ini', '[display]\nmode = custom\n')
        self.write(self.config / 'kz3.ini', '[game]\nmouse_sensitivity = 2.5\n')
        self.write(self.cache / 'cache/shaders/example', 'synthetic shader')
        self.write(self.install / 'kz3-install.ini', '[install]\nportable = 0\n')
        la.write_ini(self.root, 'online', 'check_updates', '1')
        env = dict(os.environ)
        ok, msg = la.switch_data(self.root, True, env)
        self.assertTrue(ok, msg)
        self.assertTrue(la.read_ini(self.root)['portable'])
        self.assertTrue(la.read_ini(self.root)['check_updates'])
        self.assertTrue((self.install / 'display.ini').is_file())
        self.assertFalse((self.config / 'display.ini').exists())
        self.assertTrue((self.install / 'cache/shaders/example').is_file())
        ok, msg = la.switch_data(self.root, False, env)
        self.assertTrue(ok, msg)
        self.assertFalse(la.read_ini(self.root)['portable'])
        self.assertTrue(la.read_ini(self.root)['check_updates'])
        self.assertEqual((self.config / 'kz3.ini').read_text(), '[game]\nmouse_sensitivity = 2.5\n')
        self.assertTrue((self.data / 'gamedata/save').is_file())
        self.assertTrue((self.cache / 'cache/shaders/example').is_file())
        self.assertFalse((self.install / 'portable.txt').exists())
        # A settings clash must also roll back a save move already completed.
        self.write(self.install / 'display.ini', 'existing destination setting')
        ok, msg = la.switch_data(self.root, True, env)
        self.assertFalse(ok, msg)
        self.assertTrue((self.data / 'gamedata/save').is_file())
        self.assertTrue((self.config / 'display.ini').is_file())
        self.assertFalse(la.read_ini(self.root)['portable'])

    def test_xdg_defaults_overrides_and_invalid_bases(self):
        self.layout()
        self.assertEqual(list(self.install.iterdir()), [])
        override = {'XDG_DATA_HOME': str(self.base / 'Data'), 'XDG_CONFIG_HOME': str(self.base / 'Config'),
                    'XDG_CACHE_HOME': str(self.base / 'Cache')}
        with patch.dict(os.environ, override):
            self.layout(self.base / 'Data/project-helghast', self.base / 'Config/project-helghast', self.base / 'Cache/project-helghast')
        with patch.dict(os.environ, {'XDG_DATA_HOME': 'relative', 'XDG_CONFIG_HOME': '', 'XDG_CACHE_HOME': '../cache'}):
            self.layout()
        with patch.dict(os.environ, {'APPDATA': str(self.base / 'Roaming')}):
            self.assertEqual(la.state_root(self.root), self.root)
            self.assertEqual(la.data_dir(self.root, False, dict(os.environ)), str(self.base / 'Roaming' / la.SAVE_FOLDER))

    def test_switch_rollback_keeps_preexisting_destination_and_handles_read_error(self):
        self.write(self.install / 'gamedata/existing', 'preexisting destination save')
        self.write(self.install / 'display.ini', 'preexisting destination setting')
        self.write(self.config / 'display.ini', 'source setting')
        la.write_ini(self.root, 'online', 'check_updates', '0')
        ok, msg = la.switch_data(self.root, True, dict(os.environ))
        self.assertFalse(ok, msg)
        self.assertTrue((self.install / 'gamedata/existing').is_file())
        self.assertFalse((self.data / 'gamedata').exists())
        self.assertEqual((self.install / 'display.ini').read_text(), 'preexisting destination setting')
        real_open = open

        def unreadable(path, *args, **kw):
            if os.fspath(path) == str(self.config / 'kz3-install.ini'):
                raise PermissionError('synthetic unreadable settings')
            return real_open(path, *args, **kw)

        with patch('builtins.open', side_effect=unreadable):
            ok, msg = la.switch_data(self.root, True, dict(os.environ))
        self.assertFalse(ok)
        self.assertIn('Could not read', msg)
        self.assertTrue((self.install / 'gamedata/existing').is_file())

    def test_portable_marker_saved_mode_and_one_run_flags(self):
        (self.install / 'portable.txt').touch()
        self.layout(self.install, self.install, self.install, True)
        self.assertEqual(la.build_dir(self.root), str(self.install / 'build'))
        self.assertEqual(la.read_ini(self.root)['rule'], 'portable.txt')
        (self.install / 'portable.txt').unlink()
        fr.write_install_ini(self.root, True, False)
        self.assertEqual(la.build_dir(self.root), str(self.install / 'build'))
        self.assertEqual(la.read_ini(self.root)['portable'], True)
        self.layout()   # explicit False overrides the saved mode
        env = dict(os.environ)
        for flag, expected in (('--portable', self.install), ('--appdata', self.data)):
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                la.main(['--root', self.root, '--print', flag], environ=env, ui=NoPrompt())
            command = json.loads(out.getvalue())['build']
            self.assertEqual(command[command.index('--build') + 1], str(expected / 'build'))
            self.assertIn(flag, command)

    def test_settings_and_paths_use_the_install_as_read_root(self):
        self.write(self.install / 'kz3-install.ini', '[paths]\ndump = /original\nupdate = /update\n[shaders]\nprepare = 1\n')
        la.write_ini(self.root, 'online', 'check_updates', '1')
        self.assertEqual(la.setup_paths(self.root)['dump'], '/original')
        self.assertTrue(la.read_ini(self.root)['check_updates'])
        self.assertTrue(fr.shaders_wanted(self.root, 'auto'))
        build = self.data / 'build'
        self.write(build / 'paths.json', json.dumps({'dump': 'game/disc', 'eboot': 'game/disc/fake.elf'}))
        paths = la.load_paths(self.root)
        self.assertEqual(paths['dump'], str(self.install / 'game/disc'))
        self.assertEqual(paths['eboot'], str(self.install / 'game/disc/fake.elf'))
        self.assertEqual(fr.iso_dest(fr.Ctx(self.root, str(build))), str(self.data / 'game/disc'))
        self.assertEqual(fr._save_root(type('Args', (), {'portable': False})(), self.root), str(self.data))

    def test_persisted_portable_mode_can_return_to_xdg(self):
        fr.write_install_ini(self.root, True, False)
        self.assertTrue(la.read_ini(self.root)['portable'])
        fr.write_install_ini(self.root, False, False)
        self.assertFalse(la.read_ini(self.root)['portable'])
        self.assertEqual(la.build_dir(self.root), str(self.data / 'build'))

    def test_read_only_install_first_run_launch_and_settings_restart(self):
        self.write(self.install / 'VERSION.txt', '0.1.11')
        self.write(self.install / 'port/kz3/kz3_ini.h', '"root" KZ3_CACHE_ROOT')
        self.write(self.install / 'port/kz3/main.cpp', 'synthetic payload source')
        self.write(self.install / 'lang/port_ui.tsv', 'synthetic UI')
        for font in fr.NOTICE_FONTS:
            self.write(self.install / 'fonts' / font, 'synthetic font')
        self.write(self.install / 'manifest.json', json.dumps({'files': [{'path': 'port/kz3/main.cpp', 'sha256': 'new'}]}))
        dump = self.base / 'synthetic-dump'
        (dump / 'PS3_GAME').mkdir(parents=True)
        eboot = self.base / 'synthetic.elf'
        eboot.write_text('not an ELF')
        before = {str(p.relative_to(self.install)): (p.read_bytes(), p.stat().st_mtime_ns)
                  for p in self.install.rglob('*') if p.is_file()}
        guarded = {'enabled': True, 'attempts': []}
        install = str(self.install)

        def audit(event, args):
            if not guarded['enabled']:
                return
            paths = ()
            if event == 'open':
                _, mode, flags = args
                if (mode and any(c in mode for c in 'wax+')) or flags & (os.O_WRONLY | os.O_RDWR | os.O_CREAT | os.O_TRUNC):
                    paths = args[:1]
            elif event in ('os.mkdir', 'os.remove', 'os.rmdir', 'os.utime', 'os.chmod'):
                paths = args[:1]
            elif event in ('os.rename', 'os.link', 'os.symlink'):
                paths = args[:2]
            for path in paths:
                if isinstance(path, (str, bytes, os.PathLike)):
                    value = os.path.abspath(os.fsdecode(path))
                    if value == install or value.startswith(install + os.sep):
                        guarded['attempts'].append((event, value))
                        raise AssertionError('write into read-only install: ' + value)

        # Permissions plus an audit guard: an attempted write is caught even under a privileged host.
        for p in self.install.rglob('*'):
            p.chmod(0o555 if p.is_dir() else 0o444)
        self.install.chmod(0o555)
        sys.addaudithook(audit)
        calls = []
        try:
            c = fr.Ctx(root=self.root, build=la.build_dir(self.root), dump=str(dump), eboot=str(eboot), jobs=1)
            fr.after_record(c)
            self.write(Path(c.b('obj/kz3.exe')), 'not a program')
            with contextlib.redirect_stdout(io.StringIO()):
                fr.after_stamp(c)
            self.assertEqual(la.decide(self.root), ('run', ''))
            la.write_ini(self.root, 'online', 'check_updates', '0')
            la.note(self.root, 'fixture launcher log')
            self.assertTrue((self.data / 'logs/launcher.log').is_file())
            # Changed and removed payload entries force a rebuild without touching immutable timestamps.
            self.write(Path(c.b(*fr.SOURCES_RECORD)), json.dumps({'port/kz3/main.cpp': 'old', 'removed': 'old'}))
            self.assertEqual(fr.prepare_sources(c), [c.b('obj')])
            self.assertEqual(c.touched, [])
            fr.record_sources(c)
            self.assertEqual(fr.prepare_sources(c), [])

            def fake_run(argv, **kwargs):
                calls.append((argv, kwargs))
                return 0

            with contextlib.redirect_stdout(io.StringIO()):
                rc = la.main(['--root', self.root], ui=NoPrompt(), environ=dict(os.environ), run=fake_run,
                             start=lambda *a, **k: self.fail('unexpected background process'))
            self.assertEqual(rc, 0)
            self.assertEqual(len(calls), 1)
            argv, kw = calls[0]
            self.assertEqual(argv, [str(self.data / 'build/kz3.exe')])
            self.assertEqual(kw['cwd'], str(self.data))
            self.assertEqual(kw['env']['KZ3_CONFIG_DIR'], str(self.config))
            self.assertEqual(kw['env']['KZ3_KEYBINDS'], str(self.config / 'keybinds.ini'))
            for name in ('kz3.ini', 'display.ini', 'online.ini'):
                self.assertTrue((self.config / name).is_file(), name)
            self.assertFalse((self.data / 'build/kz3.ini').exists())
            ini = la.read_game_ini(str(self.config / 'kz3.ini'))
            for key in ('eboot', 'root', 'vfs_root', 'cache_root', 'edat_cache', 'shader_cache', 'data_dir'):
                self.assertTrue(os.path.isabs(ini[key]), (key, ini[key]))
            self.assertEqual(ini['root'], self.root)
            self.assertEqual(ini['vfs_root'], str(dump))
            # Emulate the runtime's atomic replacement; a subsequent launcher rewrite must keep the setting.
            ini_path = self.config / 'kz3.ini'
            tmp = ini_path.with_name('kz3.ini.tmp')
            tmp.write_bytes(ini_path.read_bytes() + b'\nmouse_sensitivity = 2.5\n')
            os.replace(tmp, ini_path)
            v = la.game_ini(self.root, la.load_paths(self.root), False, dict(os.environ))
            la.write_game_ini(self.root, v)
            self.assertEqual(la.read_game_ini(str(ini_path))['mouse_sensitivity'], '2.5')
            la.set_game_ini_key(self.root, 'discord_presence', '1')
            self.assertEqual(la.read_game_ini(str(ini_path))['discord_presence'], '1')
            we = shaders.warm_env(self.root, dict(os.environ))
            self.assertEqual(we[0][0], str(self.data / 'build/kz3.exe'))
            self.assertEqual(we[4]['warmup'], str(self.cache / 'cache/shader-warmup'))
            self.assertEqual(we[2]['KZ3_CONFIG_DIR'], str(self.config))
            import support
            dest, skipped = support.build(self.root, str(self.data), str(self.base / 'support'), lambda s: s, 'fixture',
                                          state=str(self.data), config=str(self.config))
            self.assertFalse(skipped)
            with zipfile.ZipFile(dest) as archive:
                self.assertTrue({'launcher.log', 'display.ini', 'kz3-install.ini'} <= set(archive.namelist()))
            # Run first-run's entry point with no child tools, verifying markers/log copies stay in state.
            fake_step = fr.Step('fixture', 'Fixture', 1, lambda c: [])
            rc = fr.main(['--root', self.root, '--dump', str(dump), '--jobs', '1', '--spu-fma', 'off',
                          '--low-memory', 'off', '--cleanup', 'no'], steps=[fake_step], out=io.StringIO())
            self.assertEqual(rc, 0)
            self.assertTrue((self.data / 'build/.firstrun/01-fixture.done').is_file())
            self.assertTrue((self.data / 'logs' / fr.DEFAULT_LOG_NAME).is_file())
            self.assertEqual(guarded['attempts'], [])
        finally:
            guarded['enabled'] = False
            self.install.chmod(0o755)
            for p in self.install.rglob('*'):
                p.chmod(0o755 if p.is_dir() else 0o644)
        after = {str(p.relative_to(self.install)): (p.read_bytes(), p.stat().st_mtime_ns)
                 for p in self.install.rglob('*') if p.is_file()}
        self.assertEqual(before, after)

    def test_negative_controls_reject_broken_state_roots(self):
        real = la.state_root
        # Regression 1: old install-relative build/VFS roots, which are invalid inside an AppImage.
        with patch.object(la, 'state_root', side_effect=lambda root, *a, **k: root):
            with self.assertRaises(AssertionError):
                self.layout()
        # Regression 2: config incorrectly aliases the XDG data root, losing separate settings ownership.
        def config_in_data(root, portable=None, environ=None, kind='state', **kw):
            return real(root, portable, environ, 'data' if kind == 'config' else kind, **kw)
        with patch.object(la, 'state_root', side_effect=config_in_data):
            with self.assertRaises(AssertionError):
                self.layout()
        self.layout()  # restored implementation passes the same oracle


if __name__ == '__main__':
    unittest.main()
