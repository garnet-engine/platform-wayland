require "spec"
require "../src/garnet-platform-wayland"

describe Garnet::Platform::WaylandKeyMap do
  it "maps Linux evdev keycodes, modifiers, and pointer buttons" do
    Garnet::Platform::WaylandKeyMap.key(30).should eq Garnet::Input::Key::A
    Garnet::Platform::WaylandKeyMap.key(28).should eq Garnet::Input::Key::Enter
    Garnet::Platform::WaylandKeyMap.key(125).should eq Garnet::Input::Key::LeftSuper
    Garnet::Platform::WaylandKeyMap.key(999).should eq Garnet::Input::Key::Unknown

    mods = Garnet::Platform::WaylandKeyMap.modifiers_from_bits(1 | 2 | 32)
    mods.shift?.should be_true
    mods.control?.should be_true
    mods.num_lock?.should be_true
    mods.super?.should be_false

    Garnet::Platform::WaylandKeyMap.mouse_button(0x110).should eq Garnet::Input::MouseButton::Left
    Garnet::Platform::WaylandKeyMap.mouse_button(0x111).should eq Garnet::Input::MouseButton::Right
    Garnet::Platform::WaylandKeyMap.mouse_button(0x112).should eq Garnet::Input::MouseButton::Middle
  end

  it "decodes RFC 2483 text/uri-list file drop payloads" do
    payload = "# comment\r\nfile:///tmp/my%20scene.json\r\nfile:///home/user/hero.glb\r\n"
    Garnet::Platform::WaylandKeyMap.parse_uri_list(payload).should eq [
      "/tmp/my scene.json",
      "/home/user/hero.glb",
    ]
  end
end

{% if flag?(:linux) %}
  describe Garnet::Platform::WaylandHost do
    it "connects to a Wayland compositor, exposes native handles, wakes events, and creates an EGL GL context" do
      next unless ENV["WAYLAND_DISPLAY"]?
      options = Garnet::Platform::WindowOptions.new(
        width: 240, height: 160, title: "Wayland Host Spec",
        graphics_api: Garnet::Platform::GraphicsAPI::OpenGL,
      )
      Garnet::Platform::WaylandHost.open(options) do |window|
        window.host_kind.should eq Garnet::Platform::HostKind::Wayland
        handles = window.native_handles
        handles.wl_display.null?.should be_false
        handles.wl_surface.null?.should be_false
        handles.vulkan_extensions.should contain "VK_KHR_wayland_surface"

        window.toggle_maximize
        window.toggle_maximize
        window.closed?.should be_false
        window.title = "Renamed Wayland"
        window.cursor = Garnet::Input::Cursor::Hand
        window.cursor = Garnet::Input::Cursor::Arrow
        window.wake_events
        window.poll_events.should be_true
        window.make_gl_context_current
        window.swap_gl_buffers
        window.detach_gl_context
      end
    end
  end
{% end %}
