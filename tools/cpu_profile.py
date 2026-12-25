#!/usr/bin/env python3
"""Names the "CPU SAMPLES" of a log (gpu/shim/gow3_thread_profile.h).

    cpu_profile.py <game log> <symbols>

<symbols>: the "SYM" lines the build prints (tools/android/bionic/build_gpu.sh: base64 of the gzipped list of
llvm-nm), for example the text of `gh run view <run> --log`; or a list of `nm -n -C` as it is."""
import base64, bisect, collections, gzip, re, struct, sys


def symbols(text):
    packed = re.findall(r'SYM ([A-Za-z0-9+/=]+)\s*$', text, re.M)
    if packed:
        text = gzip.decompress(base64.b64decode(''.join(packed))).decode()
    found = []
    for line in text.splitlines():
        parts = line.split(' ', 2)
        if len(parts) == 3 and parts[1] in 'tTwWvV' and re.fullmatch('[0-9a-f]+', parts[0]):
            found.append((int(parts[0], 16), parts[2]))
    return sorted(found)


def offsets(log):
    data = b''.join(base64.b64decode(t) for t in re.findall(r'^CPU SAMPLES (\S+)$', log, re.M))
    return struct.unpack(f'<{len(data) // 4}I', data)


def main():
    table = symbols(open(sys.argv[2], errors='replace').read())
    starts = [address for address, _ in table]
    places = offsets(open(sys.argv[1], errors='replace').read())
    names = collections.Counter()
    for place in places:
        at = bisect.bisect_right(starts, place) - 1
        names[table[at][1] if at >= 0 else '?'] += 1
    for name, times in names.most_common(70):
        print(f'{times * 100 / max(len(places), 1):5.1f}%  {name[:170]}')


if __name__ == '__main__':
    main()
