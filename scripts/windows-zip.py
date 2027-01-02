"""Package the cross-build and the Windows DLLs it imports."""
from pathlib import Path
import re
import subprocess
import sys
from zipfile import ZipFile, ZIP_DEFLATED

build, ucrt, libraw, libdngio = map(Path, sys.argv[1:])
root = Path(__file__).resolve().parents[1]
cache = (build / 'CMakeCache.txt').read_text()
version = re.search(r'^CMAKE_PROJECT_VERSION:STATIC=(.+)$', cache, re.M)[1]
output = build / f'raw2dng-{version}-windows-x86_64.zip'
libraries = {p.name.lower(): p for p in (ucrt / 'bin').glob('*.dll')}
system = {'kernel32.dll', 'user32.dll', 'ole32.dll', 'ws2_32.dll', 'advapi32.dll',
          'ntdll.dll', 'msvcrt.dll', 'ucrtbase.dll', 'bcrypt.dll', 'shell32.dll', 'psapi.dll'}
pending = [build / 'raw2dng.exe']
included = set()
with ZipFile(output.with_suffix('.part'), 'w', ZIP_DEFLATED) as package:
    while pending:
        binary = pending.pop()
        if binary in included:
            continue
        included.add(binary)
        package.write(binary, binary.name)
        imports = subprocess.check_output(['x86_64-w64-mingw32ucrt-objdump', '-p', binary])
        for name in re.findall(rb'DLL Name: (\S+)', imports):
            key = name.decode('ascii').lower()
            if key in system or key.startswith('api-ms-win-'):
                continue
            if key not in libraries:
                sys.exit(f'{binary.name} needs missing DLL {key}')
            pending.append(libraries[key])


    for name in ('README.md', 'COPYING', 'BUILD.md', 'LICENSING.md', 'lens-correction-samples.md',
                 'scripts/ucrt64.sha256', 'helpers/build_profile_index.py',
                 'helpers/build_profile_index.sh', 'helpers/extract-adobe-profiles.py',
                 'helpers/extract-adobe-profiles.sh'):
        package.write(root / name, name)
    package.write(libdngio / 'LICENSE', 'licenses/libdngio.txt')
    for name in ('COPYRIGHT', 'LICENSE.LGPL', 'LICENSE.CDDL'):
        package.write(libraw / name, 'licenses/LibRaw/' + name)
    for name in ("COPYING", "LICENSE.txt"):
        package.write(build / "_deps/exiv2-src" / name, "licenses/Exiv2/" + name)
    notices = ucrt / 'share/licenses'
    for component in ('brotli', 'expat', 'highway', 'jbigkit', 'lcms2', 'lerc', 'libdeflate',
                      'libgcc', 'libjpeg-turbo', 'libjxl', 'libstdc++', 'libtiff',
                      'libwebp', 'libwinpthread', 'sqlite', 'xz', 'zlib', 'zstd'):
        for path in (notices / component).rglob('*'):
            if path.is_file():
                package.write(path, 'licenses/' + str(path.relative_to(notices)))
output.with_suffix('.part').replace(output)
print(f'Built {output}')
