Planck __VERSION__ for Linux (__ARCH__), Blood build

Planck streams a PC's desktop and games to another device with the least
delay it can. This archive holds the client and the host for Linux. The
Blood port is early work, and Blood's own cryptography and TLS have not been
audited.

  bin/planck-client    the client: opens the Planck window (-headless for a
                       benchmark with no window, -version, -help)
  bin/planck-host      the host (-version, -help)
  share/               desktop entry, hicolor icons, the udev rule and the
                       systemd user unit
  licenses/            licences of the libraries inside the programs
  install.sh           installs all of it for your user

Install for your user, to ~/.local:

  ./install.sh              the programs, desktop entry and icons
  ./install.sh --systemd    also a systemd user service for the host
  ./install.sh --prefix DIR install under DIR instead of ~/.local

Needs. glibc __GLIBC__ or later, on x86_64 a CPU with AVX2 (Intel Haswell or
AMD Zen, or newer), and these libraries of your system. Both programs need
the first group to start, planck-client all of them:

  Debian, Ubuntu:  libdbus-1-3 libdrm2 libegl1 libgbm1 libgles2
                   libpipewire-0.3-0 (0.3-0t64) libpulse0 libva2 libva-drm2
                   libwayland-client0 libxcb-randr0 libxcb-shm0
                   libxcb-xfixes0 libxcb1
    planck-client: libfontconfig1 libfreetype6 libgcc-s1 libharfbuzz0b
                   libwayland-cursor0 libxcb-render0 libxcb-xinput0
                   libxkbcommon0
  Fedora:          dbus-libs libdrm libglvnd-egl libglvnd-gles mesa-libgbm
                   pipewire-libs pulseaudio-libs libva libwayland-client
                   libxcb
    planck-client: fontconfig freetype harfbuzz libgcc libwayland-cursor
                   libxkbcommon

The window is drawn with Vulkan, so planck-client also needs your GPU's
Vulkan driver. Both X.Org and Wayland sessions work. These are used when present:

  libX11 and libXtst        host input on X.Org when /dev/uinput is closed
  wl-clipboard (Wayland) or xclip / xsel (X.Org)   clipboard sharing
  xdg-desktop-portal        screen capture on Wayland, and host input there
                            when /dev/uinput is closed

Host input. The host injects keys, mouse and gamepads through /dev/uinput,
which works on X.Org and Wayland. Your user needs access to it:

  sudo cp share/planck/60-planck-uinput.rules /etc/udev/rules.d/
  echo uinput | sudo tee /etc/modules-load.d/uinput.conf
  sudo modprobe uinput
  sudo udevadm control --reload-rules
  sudo udevadm trigger --name-match=uinput

then log in again. Without it, the host falls back to X11 XTest on X.Org,
and to the RemoteDesktop portal (which asks for your permission) on
Wayland; the portal moves the mouse by relative motion only. Set
PLANCK_INJECT_BACKEND to uinput, xtest or portal to force one.

Host as a service. install.sh --systemd puts planck-host.service in
~/.config/systemd/user. Start it with:

  systemctl --user enable --now planck-host

It starts with your graphical session, so the host sees your display.

Gamepads. A client reads controllers from /dev/input/event*; the desktop
grants the logged-in user access. The host presents virtual Xbox 360
controllers through uinput.

This build sends no telemetry.

Planck is Apache-2.0 (LICENSE). Third-party notices: THIRD_PARTY_NOTICES.md
and licenses/.
https://planck.gg  https://github.com/ramarivera/planck
