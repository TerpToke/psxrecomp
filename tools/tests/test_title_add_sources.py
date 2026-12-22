"""title.py add: which psxrecomp and recomp-ui a new title attaches."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import title  # noqa: E402

FORK = 'https://github.com/someone'


def fake_git(origin, branch, remotes):
    """remotes: {url: [branches]}; anything else is unreadable."""
    def answer(*argv):
        argv = list(map(str, argv))
        if 'get-url' in argv:
            return origin
        if 'symbolic-ref' in argv:
            return branch
        if '--heads' in argv:
            return 'sha' if argv[-1].removeprefix('refs/heads/') in remotes.get(argv[-2], []) else ''
        return 'sha' if argv[1] in remotes else ''
    return mock.patch.object(title, 'git_output', answer)


class SourceTest(unittest.TestCase):
    def test_engine_source(self):
        cases = {
            'https://github.com/someone/psxrecomp.git': FORK,
            'https://github.com/someone/psxrecomp': FORK,
            'https://user:secret@github.com/someone/psxrecomp.git': FORK,
            'git@github.com:someone/psxrecomp.git': 'git@github.com:someone',
            'https://github.com/someone/renamed.git': '',
            'C:/clones/psxrecomp': '',
            '': '',
        }
        for origin, expected in cases.items():
            self.assertEqual(title.engine_source(origin), expected, origin)

    def test_follows_the_engine_clone(self):
        with fake_git(FORK + '/psxrecomp.git', 'kit', {FORK + '/recomp-ui.git': ['kit']}):
            self.assertEqual(title.dependency_source('recomp-ui'), (FORK + '/recomp-ui.git', 'kit'))

    def test_inferred_source_falls_back(self):
        default = title.DEFAULT_SOURCE + '/recomp-ui.git'
        with fake_git(FORK + '/psxrecomp.git', 'feature', {default: ['master']}):
            self.assertEqual(title.dependency_source('recomp-ui'), (default, ''))

    def test_explicit_choices_must_exist(self):
        with fake_git('', '', {FORK + '/recomp-ui.git': ['master']}):
            with self.assertRaises(SystemExit):
                title.dependency_source('recomp-ui', FORK, 'kit')
            with self.assertRaises(SystemExit):
                title.dependency_source('recomp-ui', 'https://github.com/nobody')

    def test_disc_data_is_ignored(self):
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(['git', 'init', '-q', tmp], check=True)
            Path(tmp, '.gitignore').write_text(title.GITIGNORE, encoding='utf-8')
            for path in ('.cache/a', 'disc/a', 'dist/a.zip', 'build/a', 'saves/a', 'Game (Track 1).bin'):
                done = subprocess.run(['git', '-C', tmp, 'check-ignore', '-q', path])
                self.assertEqual(done.returncode, 0, path)


if __name__ == '__main__':
    unittest.main()
