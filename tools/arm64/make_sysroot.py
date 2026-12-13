#!/usr/bin/env python3
"""Builds a Debian arm64 sysroot for cross-compiling the game for ARM64 Linux (e.g. a Debian userland
inside Termux on an Android handheld), without debootstrap or qemu: reads the Debian package index,
resolves dependencies of the packages below, downloads the .deb files and unpacks them.

  make_sysroot.py <sysroot dir> [--suite trixie] [--mirror https://deb.debian.org/debian]
"""
import argparse
import io
import lzma
import os
import re
import subprocess
import sys
import urllib.request

ROOTS = [
    'libc6-dev', 'libstdc++-14-dev', 'libgcc-14-dev', 'linux-libc-dev',
    'libvulkan-dev',
    'libx11-dev', 'libxext-dev', 'libxrandr-dev', 'libxcursor-dev', 'libxi-dev', 'libxfixes-dev',
    'libxss-dev', 'libxkbcommon-dev', 'libxtst-dev', 'libwayland-dev', 'libegl-dev', 'libgles-dev',
    'libasound2-dev', 'libpulse-dev', 'libdbus-1-dev', 'libudev-dev',
    'libx11-xcb-dev', 'libxcb1-dev',
    'libdrm-dev', 'libexpat1-dev', 'zlib1g-dev', 'libzstd-dev', 'libxcb-dri3-dev', 'libxcb-present-dev',
    'libxcb-xfixes0-dev', 'libxcb-randr0-dev', 'libxcb-shm0-dev', 'libxcb-sync-dev', 'libxshmfence-dev',
    'libxxf86vm-dev', 'wayland-protocols',
]
# Never needed in a build sysroot (scripts, daemons, docs).
SKIP = {'perl-base', 'dpkg', 'debconf', 'bash', 'coreutils', 'tar', 'install-info', 'sensible-utils',
        'init-system-helpers', 'adduser', 'passwd', 'login', 'systemd', 'udev', 'dbus', 'dbus-bin',
        'dbus-daemon', 'dbus-system-bus-common', 'dbus-session-bus-common', 'pulseaudio', 'libpam0g',
        'gcc-14-base', 'debianutils', 'base-files', 'mawk', 'sed', 'grep', 'findutils'}


def fetch(url):
    with urllib.request.urlopen(url, timeout=120) as r:
        return r.read()


def parse_packages(text):
    pkgs, cur = {}, {}
    key = None
    for line in text.splitlines():
        if not line:
            if 'Package' in cur:
                pkgs.setdefault(cur['Package'], cur)
            cur, key = {}, None
            continue
        if line[0] in ' \t' and key:
            cur[key] += line
            continue
        key, _, value = line.partition(':')
        cur[key] = value.strip()
    if 'Package' in cur:
        pkgs.setdefault(cur['Package'], cur)
    # virtual packages
    provides = {}
    for name, p in pkgs.items():
        for item in p.get('Provides', '').split(','):
            v = item.strip().split(' ')[0]
            if v:
                provides.setdefault(v, name)
    return pkgs, provides


def deps_of(p):
    out = []
    for field in ('Depends', 'Pre-Depends'):
        for alt in p.get(field, '').split(','):
            alt = alt.strip()
            if not alt:
                continue
            first = alt.split('|')[0].strip()
            name = re.split(r'[\s(:]', first)[0]
            if name:
                out.append(name)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('sysroot')
    ap.add_argument('--suite', default='trixie')
    ap.add_argument('--mirror', default='https://deb.debian.org/debian')
    args = ap.parse_args()
    os.makedirs(args.sysroot, exist_ok=True)
    cache = os.path.join(args.sysroot + '-debs')
    os.makedirs(cache, exist_ok=True)

    idx_url = f'{args.mirror}/dists/{args.suite}/main/binary-arm64/Packages.xz'
    print('index', idx_url)
    pkgs, provides = parse_packages(lzma.decompress(fetch(idx_url)).decode('utf-8', 'replace'))

    want, queue = set(), list(ROOTS)
    while queue:
        name = queue.pop()
        if name in want or name in SKIP:
            continue
        real = name if name in pkgs else provides.get(name)
        if not real:
            print('  (not found, skipped)', name)
            continue
        if real in want or real in SKIP:
            continue
        want.add(real)
        queue.extend(deps_of(pkgs[real]))
    print(len(want), 'packages')

    for name in sorted(want):
        p = pkgs[name]
        deb = os.path.join(cache, os.path.basename(p['Filename']))
        if not os.path.exists(deb):
            data = fetch(f"{args.mirror}/{p['Filename']}")
            with open(deb, 'wb') as f:
                f.write(data)
        # .deb = ar archive with data.tar.{xz,zst,gz}; bsdtar reads both layers.
        members = subprocess.run(['ar', 't', deb], capture_output=True, text=True, check=True).stdout.split()
        data_member = next(m for m in members if m.startswith('data.tar'))
        raw = subprocess.run(['ar', 'p', deb, data_member], capture_output=True, check=True).stdout
        subprocess.run(['bsdtar', '-xf', '-', '-C', args.sysroot], input=raw, check=True)
    # Absolute symlinks inside the sysroot point at the build machine; make them relative.
    for dirpath, dirnames, filenames in os.walk(args.sysroot):
        for n in filenames + dirnames:
            full = os.path.join(dirpath, n)
            if os.path.islink(full):
                target = os.readlink(full)
                if target.startswith('/'):
                    new = os.path.relpath(os.path.join(args.sysroot, target.lstrip('/')), dirpath)
                    os.remove(full)
                    os.symlink(new, full)
    # Merged /usr (Debian): /lib, /bin, /sbin point into usr/ (normally made by base-files).
    for d in ('lib', 'bin', 'sbin'):
        link = os.path.join(args.sysroot, d)
        if not os.path.lexists(link) and os.path.isdir(os.path.join(args.sysroot, 'usr', d)):
            os.symlink(os.path.join('usr', d), link)
    print('sysroot ready:', args.sysroot)


if __name__ == '__main__':
    main()
