#!/usr/bin/env python3
"""Resolve/download Debian development dependencies, extract without installation."""
import getpass
from pathlib import Path
import re
import shlex
import subprocess
import sys
from urllib.parse import unquote

cache = Path(sys.argv[1]).resolve()
packages = sys.argv[2:]
root = cache / 'sysroot'
downloads = cache / 'debs'
lists = cache / 'apt-lists'
for directory in (root, downloads, lists / 'partial', cache / 'apt-log'):
    directory.mkdir(parents=True, exist_ok=True)
# Limit the private index to the current distribution and native architecture;
# unrelated third-party/foreign-architecture host repositories are unnecessary.
os_release = {}
for line in Path('/etc/os-release').read_text().splitlines():
    if '=' in line:
        key, value = line.split('=', 1)
        os_release[key] = value.strip('"')
arch = subprocess.check_output(['dpkg', '--print-architecture'], text=True).strip()
suite = os_release.get('VERSION_CODENAME', '')
distro = os_release.get('ID', '')
if not suite or distro not in ('ubuntu', 'debian'):
    raise SystemExit('Local package download supports Ubuntu and Debian only')
if distro == 'ubuntu':
    mirror = 'https://archive.ubuntu.com/ubuntu' if arch in ('amd64', 'i386') else 'https://ports.ubuntu.com/ubuntu-ports'
    security = 'https://security.ubuntu.com/ubuntu' if arch in ('amd64', 'i386') else mirror
    keyring = '/usr/share/keyrings/ubuntu-archive-keyring.gpg'
    sources = [(mirror, suite, 'main universe'), (mirror, suite+'-updates', 'main universe'),
               (security, suite+'-security', 'main universe')]
else:
    keyring = '/usr/share/keyrings/debian-archive-keyring.gpg'
    sources = [('https://deb.debian.org/debian', suite, 'main')]
    if suite not in ('sid', 'unstable', 'experimental'):
        sources += [('https://deb.debian.org/debian', suite+'-updates', 'main'),
                    ('https://security.debian.org/debian-security', suite+'-security', 'main')]
source_file = cache / 'apt-sources.list'
source_file.write_text(''.join(f'deb [arch={arch} signed-by={keyring}] {url} {release} {components}\n'
                               for url, release, components in sources))
options = ['-o', 'Dir::Etc::sourcelist=' + str(source_file), '-o', 'Dir::Etc::sourceparts=-',
           '-o', 'APT::Update::Error-Mode=any', '-o', 'Acquire::Retries=0', '-o', 'Acquire::http::Timeout=20',
           '-o', 'Acquire::https::Timeout=20', '-o', 'Debug::NoLocking=true', '-o', 'APT::Sandbox::User=' + getpass.getuser(),
           '-o', 'Dir::State::lists=' + str(lists), '-o', 'Dir::Cache=' + str(cache / 'apt-cache'),
           '-o', 'Dir::Log=' + str(cache / 'apt-log')]
# apt still verifies signed distro metadata using the host's configured keys.
if not (cache / 'apt-updated').exists() or not any(lists.glob('*Packages*')):
    subprocess.run(['apt-get', *options, 'update'], check=True)
    (cache / 'apt-updated').touch()
# Resolve against an empty status file so installed packages do not hide the
# runtime/development dependency closure. APT chooses valid alternatives.
plan_result = subprocess.run(['apt-get', *options, '-o', 'Dir::State::status=/dev/null',
                              '--print-uris', '--yes', '--download-only', '--no-install-recommends',
                              'install', *packages], capture_output=True, text=True)
if plan_result.returncode:
    raise SystemExit(plan_result.stderr + plan_result.stdout)
plan = plan_result.stdout
count = 0
for line in plan.splitlines():
    if not line.startswith("'"):
        continue
    fields = shlex.split(line)
    filename = unquote(fields[1])
    match = re.fullmatch(r'(.+?)_(.+)_(.+)\.deb', filename)
    if not match:
        raise ValueError('Unexpected package filename: ' + filename)
    package, version, arch = match.groups()
    archive = downloads / filename
    if not archive.exists():
        subprocess.run(['apt-get', *options, 'download', f'{package}:{arch}={version}'],
                       cwd=downloads, check=True)
    # apt may escape the epoch in its output filename.
    if not archive.exists():
        candidates = [p for p in downloads.glob('*.deb') if unquote(p.name) == filename]
        if len(candidates) != 1:
            raise FileNotFoundError(filename)
        archive = candidates[0]
    if package not in ('libc6', 'libgcc-s1', 'libstdc++6'):
        subprocess.run(['dpkg-deb', '--extract', str(archive), str(root)], check=True)
    count += 1
if count == 0:
    raise RuntimeError('APT returned no packages; check the configured repositories')
# pkg-config normally embeds /usr; relocate only those absolute paths.
for pc in (root / 'usr').rglob('*.pc'):
    original = pc.read_text()
    relocated = re.sub(r'(^|[= \t]|-I|-L)/(usr|lib)(?=/|\s|$)',
                       lambda m: m.group(1) + str(root) + '/' + m.group(2), original, flags=re.MULTILINE)
    pc.write_text(relocated)
print(f'Extracted {count} packages into {root}; no system packages installed.')
