# The build machine of the Blood Linux release (scripts/bundle-blood-linux.sh).
# A program needs the glibc it was linked with or a later one, so this is an
# older distribution: Debian 12, glibc 2.36. It compiles only; the Blood
# toolchain and the source are mounted into it.
FROM docker.io/library/debian:12-slim@sha256:89752e4ca018819124905ecbc6990f385c0e2aab3b7cf7ccb104d7ad3fc5ab5b
RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates curl git make patch perl pkg-config qemu-user unzip xz-utils \
      gcc g++ clang-19 lld-19 libwayland-bin wayland-protocols \
      libdbus-1-dev libdrm-dev libegl-dev libfontconfig-dev libfreetype-dev \
      libgbm-dev libgles-dev libharfbuzz-dev libpipewire-0.3-dev libpulse-dev \
      libva-dev libwayland-dev libxcb1-dev libxcb-randr0-dev libxcb-render0-dev \
      libxcb-shm0-dev libxcb-xfixes0-dev libxcb-xinput-dev libxcb-xkb-dev \
      libxcb-xtest0-dev libxkbcommon-dev libxkbcommon-x11-dev \
  && ln -s clang-19 /usr/bin/clang && ln -s clang++-19 /usr/bin/clang++ && ln -s ld.lld-19 /usr/bin/ld.lld \
  && rm -rf /var/lib/apt/lists/*
