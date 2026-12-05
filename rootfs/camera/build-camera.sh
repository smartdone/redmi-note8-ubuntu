#!/bin/bash
# Builds the camera userspace from the source tarballs unpacked in /tmp/camera
# (see scripts/build-rootfs.sh; also usable in a plain Ubuntu 24.04 arm64
# container with DESTDIR set to stage the result):
#   libcamera 0.8.0 -> /usr/local: simple pipeline + software ISP (debayer,
#     AWB, AE on the GPU via EGL/GLES) for the Qualcomm CAMSS raw sensors;
#     noble's libcamera 0.2 has no software ISP.
#   PipeWire 1.0.5 libcamera SPA plugin (noble's PipeWire version), rebuilt
#     against it -> /usr/lib/aarch64-linux-gnu/spa-0.2/libcamera, the path of
#     noble's libspa-0.2-libcamera package (which must not be installed).
#   PipeWire 1.0.5 GStreamer plugin (pipewiresrc, used by GNOME Snapshot)
#     with the image orientation fix, in place of noble's (dpkg-divert).
# Then removes the build dependencies.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
cd /tmp/camera
DESTDIR=${DESTDIR:-}

RUNTIME="libyaml-0-2 libdw1t64 libunwind8 libudev1 libevent-2.1-7t64
         libevent-pthreads-2.1-7t64 libjpeg-turbo8 libtiff6 libdrm2 libegl1
         libgles2 libgbm1 libgstreamer1.0-0 libgstreamer-plugins-base1.0-0
         libssl3t64"
BUILD="build-essential ninja-build pkg-config python3-yaml python3-ply
       python3-jinja2 libyaml-dev libssl-dev openssl libdw-dev libunwind-dev
       libudev-dev libevent-dev libdrm-dev libjpeg-dev libtiff-dev libegl-dev
       libgles-dev libgbm-dev libgstreamer1.0-dev
       libgstreamer-plugins-base1.0-dev libdbus-1-dev"
# Only build dependencies that were not there before are removed afterwards
# (openssl, python3-yaml etc. are part of the image already).
before=$(dpkg-query -W -f '${db:Status-Abbrev} ${Package}\n' | awk '/^ii/ {print $2}' | sort)
apt-get install -y --no-install-recommends $RUNTIME $BUILD
MESON="python3 /tmp/camera/meson-1.7.2/meson.py"

(cd libcamera-v0.8.0 &&
 patch -p1 < ../libcamera-0.8.0-ginkgo-sensors.patch &&
 $MESON setup build --prefix=/usr/local --buildtype=release \
     -Dpipelines=simple -Dipas=softisp -Dsoftisp-gpu=enabled \
     -Dcam=enabled -Dcam-output-kms=disabled -Dcam-output-sdl2=disabled \
     -Dgstreamer=enabled -Dqcam=disabled -Dlc-compliance=disabled \
     -Dpycamera=disabled -Ddocumentation=disabled -Dtracing=disabled \
     -Dtest=false -Dudev=enabled -Dv4l2=enabled &&
 ninja -C build && DESTDIR=$DESTDIR ninja -C build install &&
 # staging (DESTDIR) in a throwaway container: also install it there, for
 # building the PipeWire plugin against it
 if [ -n "$DESTDIR" ]; then DESTDIR= ninja -C build install >/dev/null; fi)

# PipeWire's libcamera and GStreamer plugins only.
export PKG_CONFIG_PATH=/usr/local/lib/aarch64-linux-gnu/pkgconfig
(cd pipewire-1.0.5 &&
 for p in ../pipewire-1.0.5-*.patch; do [ -e "$p" ] && patch -p1 < "$p"; done
 $MESON setup build --prefix=/usr --buildtype=release -Dcpp_std=c++20 \
     -Dauto_features=disabled -Dspa-plugins=enabled -Dlibcamera=enabled \
     -Dgstreamer=enabled -Dgstreamer-device-provider=enabled \
     -Dsession-managers=[] -Dexamples=disabled -Dtests=disabled \
     -Dman=disabled -Ddocs=disabled &&
 ninja -C build spa/plugins/libcamera/libspa-libcamera.so src/gst/libgstpipewire.so &&
 install -D -m 0644 build/spa/plugins/libcamera/libspa-libcamera.so \
     $DESTDIR/usr/lib/aarch64-linux-gnu/spa-0.2/libcamera/libspa-libcamera.so &&
 GST=/usr/lib/aarch64-linux-gnu/gstreamer-1.0/libgstpipewire.so &&
 if [ -z "$DESTDIR" ]; then
     dpkg-divert --local --rename --divert $GST.noble --add $GST
 fi &&
 install -D -m 0644 build/src/gst/libgstpipewire.so $DESTDIR$GST)
[ -z "$DESTDIR" ] && ldconfig

if [ -z "$DESTDIR" ]; then
    apt-mark manual $RUNTIME >/dev/null
    added=$(printf '%s\n' $BUILD | sort | comm -23 - <(echo "$before"))
    [ -n "$added" ] && apt-get purge -y $added
    apt-get autoremove -y --purge
    apt-get clean
fi
