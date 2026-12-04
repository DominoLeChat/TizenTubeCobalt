#!/usr/bin/env bash
# Frees as much disk as possible on a GitHub-hosted Ubuntu runner and mounts a
# single large volume (root free space + /mnt free space, merged with LVM) at
# the given path. A Chromium/Cobalt Android checkout plus its out/ directory
# needs well over the ~14 GB a standard runner offers by default.
set -euo pipefail

MOUNT_PATH="${1:?usage: free_disk.sh <mount path>}"
ROOT_RESERVE_MB="${ROOT_RESERVE_MB:-6144}"
MNT_RESERVE_MB="${MNT_RESERVE_MB:-512}"
SWAP_MB="${SWAP_MB:-8192}"

echo "::group::Disk before cleanup"
df -h
echo "::endgroup::"

# Preinstalled toolchains Cobalt does not use (it brings its own clang, JDK,
# Android SDK/NDK through gclient). Keep /usr/lib/jvm for keytool.
sudo rm -rf \
  /usr/share/dotnet /usr/local/lib/android /opt/ghc /usr/local/.ghcup \
  /opt/hostedtoolcache/CodeQL /opt/hostedtoolcache/go /opt/hostedtoolcache/PyPy \
  /opt/hostedtoolcache/Ruby /usr/local/share/boost /usr/share/swift \
  /usr/local/share/powershell /usr/local/julia* /opt/az /opt/microsoft \
  /usr/local/share/chromium /opt/google/chrome /usr/lib/firefox \
  /usr/local/lib/node_modules /usr/share/miniconda /opt/pipx || true
sudo docker image prune --all --force >/dev/null 2>&1 || true
sudo apt-get clean || true

# Recreate swap on the root disk (linking libchrobalt can spike memory).
sudo swapoff -a || true
sudo rm -f /mnt/swapfile /swapfile || true
sudo fallocate -l "${SWAP_MB}M" /swapfile
sudo chmod 600 /swapfile
sudo mkswap /swapfile >/dev/null
sudo swapon /swapfile

root_free_mb=$(( $(df --output=avail -k / | tail -1) / 1024 ))
mnt_free_mb=0
if mountpoint -q /mnt; then
  mnt_free_mb=$(( $(df --output=avail -k /mnt | tail -1) / 1024 ))
fi
root_pv_mb=$(( root_free_mb - ROOT_RESERVE_MB ))
mnt_pv_mb=$(( mnt_free_mb - MNT_RESERVE_MB ))

pvs=()
if (( root_pv_mb > 1024 )); then
  sudo fallocate -l "${root_pv_mb}M" /pv-root.img
  pvs+=("$(sudo losetup --find --show /pv-root.img)")
fi
if (( mnt_pv_mb > 1024 )); then
  sudo fallocate -l "${mnt_pv_mb}M" /mnt/pv-mnt.img
  pvs+=("$(sudo losetup --find --show /mnt/pv-mnt.img)")
fi

sudo mkdir -p "${MOUNT_PATH}"
if (( ${#pvs[@]} > 0 )); then
  sudo pvcreate -q "${pvs[@]}"
  sudo vgcreate -q buildvg "${pvs[@]}"
  sudo lvcreate -q -l 100%FREE -n buildlv buildvg
  sudo mkfs.ext4 -q -m 0 -E nodiscard,lazy_itable_init=1 /dev/buildvg/buildlv
  sudo mount -o noatime /dev/buildvg/buildlv "${MOUNT_PATH}"
fi
sudo chown "$(id -u):$(id -g)" "${MOUNT_PATH}"

echo "::group::Disk after cleanup"
df -h
free -h
echo "::endgroup::"
