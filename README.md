# garnet-platform-wayland

First-party native Linux Wayland implementation of the `garnet-platform`
desktop windowing contract (`Garnet::Platform::WaylandWindow` and
`Garnet::Platform::WaylandHost`), with no X11 dependency.

Uses `libwayland-client`, `xdg-shell`, `libxkbcommon`, `libwayland-cursor`,
and `libwayland-egl` / EGL for OpenGL 3.3 Core contexts, and exports
`wl_display` / `wl_surface` handles for Vulkan (`VK_KHR_wayland_surface`).
Supports keyboard/pointer input, clipboard, `text/uri-list` file drops,
cursors, and `eventfd`-backed cross-thread wakeups.
