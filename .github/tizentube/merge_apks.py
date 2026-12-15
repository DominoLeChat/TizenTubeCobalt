#!/usr/bin/env python3
# Copyright 2026 The TizenTube Cobalt Authors. All Rights Reserved.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
"""Merges the 64-bit and 32-bit TizenTube Cobalt APKs into one universal APK.

The two builds come from the same sources, so apart from their native
libraries (lib/arm64-v8a/ and lib/armeabi-v7a/) they hold the same files. The
universal APK is the 64-bit APK plus the 32-bit libraries. At each install,
Android picks the libraries of the device's preferred ABI: arm64-v8a on a
64-bit device, armeabi-v7a on a device that only runs 32-bit apps, such as the
2019 NVIDIA SHIELD TV (whose fixes are in the 32-bit build, as before).

Every other file must be identical in both APKs, or the 32-bit libraries could
read data that was built for the 64-bit ones; the merge fails otherwise. The
only tolerated difference is in classes*.dex, whose
org.chromium.build.NativeLibraries.sSupport32Bit / sSupport64Bit flags follow
the architecture (only Chrome's own split loader reads them).

The output is unsigned and aligned like zipalign -P 16 4: uncompressed native
libraries start on a 16 KiB boundary (page size of newer devices), other
uncompressed files on 4 bytes. Sign it with
"apksigner sign --alignment-preserved ...".

Usage: merge_apks.py --base 64bit.apk --extra 32bit.apk --output universal.apk
"""

import argparse
import re
import struct
import sys
import zipfile

LIB_ALIGNMENT = 16384
DEFAULT_ALIGNMENT = 4
# Extra field that zipalign and apksigner use for alignment padding.
ALIGNMENT_EXTRA_ID = 0xD935

# Files whose content may differ between the two builds, see the docstring.
TOLERATED_DIFFERENCES = re.compile(r'^classes\d*\.dex$')
# v1 (JAR) signature files of the inputs: dropped, the output is signed again.
SIGNATURE_FILES = re.compile(
    r'^META-INF/([^/]+\.(SF|RSA|DSA|EC)|MANIFEST\.MF)$', re.IGNORECASE)


class MergeError(Exception):
  pass


def abis(zf):
  return sorted({
      name.split('/')[1]
      for name in zf.namelist()
      if name.startswith('lib/') and name.count('/') >= 2
  })


def is_lib(name):
  return name.startswith('lib/')


def check_same_files(base, extra):
  """Raises MergeError unless both APKs hold the same non-library files."""
  base_files = {
      i.filename: i
      for i in base.infolist()
      if not is_lib(i.filename) and not SIGNATURE_FILES.match(i.filename)
  }
  extra_files = {
      i.filename: i
      for i in extra.infolist()
      if not is_lib(i.filename) and not SIGNATURE_FILES.match(i.filename)
  }
  problems = []
  for name in sorted(set(base_files) ^ set(extra_files)):
    where = 'the 64-bit' if name in base_files else 'the 32-bit'
    problems.append(f'{name}: only in {where} APK')
  tolerated = []
  for name in sorted(set(base_files) & set(extra_files)):
    a, b = base_files[name], extra_files[name]
    if a.CRC == b.CRC and a.file_size == b.file_size:
      continue
    if TOLERATED_DIFFERENCES.match(name):
      tolerated.append(name)
      continue
    problems.append(f'{name}: differs ({a.file_size} bytes, CRC {a.CRC:08x} '
                    f'vs {b.file_size} bytes, CRC {b.CRC:08x})')
  if problems:
    raise MergeError(
        'The 32-bit and 64-bit APKs must hold the same files apart from '
        'lib/:\n  ' + '\n  '.join(problems))
  return tolerated


def aligned_extra(offset, name, alignment):
  """Extra field that makes the data of an entry start on `alignment`."""
  header_end = offset + 30 + len(name.encode('utf-8')) + 6
  padding = (-header_end) % alignment
  return struct.pack('<HHH', ALIGNMENT_EXTRA_ID, 2 + padding,
                     alignment) + b'\0' * padding


def copy_entry(source, info, out):
  data = source.read(info.filename)
  new = zipfile.ZipInfo(info.filename, date_time=info.date_time)
  new.compress_type = info.compress_type
  new.external_attr = info.external_attr
  new.create_system = info.create_system
  if info.compress_type == zipfile.ZIP_STORED:
    alignment = LIB_ALIGNMENT if info.filename.endswith(
        '.so') else DEFAULT_ALIGNMENT
    new.extra = aligned_extra(out.fp.tell(), info.filename, alignment)
  out.writestr(new, data)


def merge(base_path, extra_path, output_path):
  with zipfile.ZipFile(base_path) as base, zipfile.ZipFile(extra_path) as extra:
    base_abis, extra_abis = abis(base), abis(extra)
    if not base_abis or not extra_abis:
      raise MergeError(f'Both APKs need native libraries (64-bit: '
                       f'{base_abis}, 32-bit: {extra_abis})')
    if set(base_abis) & set(extra_abis):
      raise MergeError(f'Both APKs have libraries for {base_abis} / '
                       f'{extra_abis}: nothing to merge')
    tolerated = check_same_files(base, extra)

    base_entries = [
        i for i in base.infolist() if not SIGNATURE_FILES.match(i.filename)
    ]
    extra_libs = [
        i for i in extra.infolist()
        if is_lib(i.filename) and not i.filename.endswith('/')
    ]
    # The 32-bit libraries go right after the 64-bit ones.
    last_lib = max(
        (n for n, i in enumerate(base_entries) if is_lib(i.filename)),
        default=len(base_entries) - 1)
    order = [(base, i) for i in base_entries[:last_lib + 1]]
    order += [(extra, i) for i in extra_libs]
    order += [(base, i) for i in base_entries[last_lib + 1:]]

    with zipfile.ZipFile(output_path, 'w', allowZip64=False) as out:
      for source, info in order:
        copy_entry(source, info, out)
  return base_abis + extra_abis, tolerated


def check_alignment(path):
  """Returns the uncompressed entries that are not aligned, like zipalign -c."""
  bad = []
  with zipfile.ZipFile(path) as zf, open(path, 'rb') as f:
    for info in zf.infolist():
      if info.compress_type != zipfile.ZIP_STORED:
        continue
      f.seek(info.header_offset)
      header = f.read(30)
      name_len, extra_len = struct.unpack('<HH', header[26:30])
      data_offset = info.header_offset + 30 + name_len + extra_len
      alignment = LIB_ALIGNMENT if info.filename.endswith(
          '.so') else DEFAULT_ALIGNMENT
      if data_offset % alignment:
        bad.append(info.filename)
  return bad


def main(argv):
  parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
  parser.add_argument('--base', required=True, help='64-bit APK')
  parser.add_argument('--extra', required=True, help='32-bit APK')
  parser.add_argument('--output', required=True, help='Universal APK')
  args = parser.parse_args(argv)
  try:
    all_abis, tolerated = merge(args.base, args.extra, args.output)
  except MergeError as e:
    print(f'::error::{e}', file=sys.stderr)
    return 1
  bad = check_alignment(args.output)
  if bad:
    print(f'::error::Unaligned entries: {bad}', file=sys.stderr)
    return 1
  for name in tolerated:
    print(f'{name} differs between the builds (NativeLibraries flags): '
          'using the 64-bit one.')
  print(f'Universal APK {args.output}: {", ".join(all_abis)}')
  return 0


if __name__ == '__main__':
  sys.exit(main(sys.argv[1:]))
