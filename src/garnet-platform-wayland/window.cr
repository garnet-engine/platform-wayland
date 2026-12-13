{% skip_file unless flag?(:linux) %}

@[Link(ldflags: "#{__DIR__}/../../native/libwayland_bridge.a -lwayland-client -lwayland-cursor -lwayland-egl -lxkbcommon -lEGL")]
lib LibGarnetWayland
  struct Event
    kind : Int32
    code : Int32
    state : Int32
    modifiers : Int32
    x : Float32
    y : Float32
    dx : Float32
    dy : Float32
    width : Int32
    height : Int32
    fb_width : Int32
    fb_height : Int32
    text : StaticArray(UInt8, 128)
  end

  fun error = gwl_error : UInt8*
  fun open = gwl_window_open(width : Int32, height : Int32, title : UInt8*, want_gl : Int32, vsync : Int32) : Void*
  fun close = gwl_window_close(window : Void*)
  fun poll = gwl_window_poll(window : Void*) : Int32
  fun wait = gwl_window_wait(window : Void*, timeout_ms : Int32)
  fun wake = gwl_window_wake(window : Void*)
  fun next_event = gwl_window_next_event(window : Void*, out_ev : Event*) : Int32
  fun take_drop_uris = gwl_window_take_drop_uris(window : Void*) : UInt8*
  fun size = gwl_window_size(window : Void*, lw : Int32*, lh : Int32*, fb_w : Int32*, fb_h : Int32*)
  fun set_title = gwl_window_set_title(window : Void*, title : UInt8*)
  fun set_close_requested = gwl_window_set_close_requested(window : Void*, value : Int32)
  fun focused = gwl_window_focused(window : Void*) : Int32
  fun modifiers = gwl_window_modifiers(window : Void*) : Int32
  fun set_cursor = gwl_window_set_cursor(window : Void*, shape : Int32)
  fun set_fullscreen = gwl_window_set_fullscreen(window : Void*, enabled : Int32)
  fun toggle_maximize = gwl_window_toggle_maximize(window : Void*)
  fun minimize = gwl_window_minimize(window : Void*)
  fun begin_drag = gwl_window_begin_drag(window : Void*)
  fun clipboard_get = gwl_window_clipboard_get(window : Void*) : UInt8*
  fun clipboard_set = gwl_window_clipboard_set(window : Void*, text : UInt8*)
  fun free = gwl_free(ptr : Void*)
  fun display = gwl_window_display(window : Void*) : Void*
  fun surface = gwl_window_surface(window : Void*) : Void*
  fun gl_make_current = gwl_gl_make_current(window : Void*) : Int32
  fun gl_detach = gwl_gl_detach(window : Void*)
  fun gl_swap = gwl_gl_swap(window : Void*) : Int32
  fun gl_swap_interval = gwl_gl_swap_interval(window : Void*, interval : Int32)
end

module Garnet::Platform
  # First-party native Linux Wayland `Window` (no X11) built on
  # `libwayland-client`, `xdg-shell`, `libxkbcommon`, and `libwayland-egl`.
  class WaylandWindow < Window
    @handle : Void*
    @close_requested = false
    @closed = false

    def initialize(options : WindowOptions)
      want_gl = options.graphics_api.open_gl? ? 1 : 0
      @handle = LibGarnetWayland.open(options.width, options.height, options.title, want_gl, options.vsync ? 1 : 0)
      raise Error.new(String.new(LibGarnetWayland.error)) if @handle.null?
    end

    def host_kind : HostKind
      HostKind::Wayland
    end

    def poll_events(& : WindowEvent ->) : Bool
      return false if @closed
      open = LibGarnetWayland.poll(@handle) != 0
      raw = uninitialized LibGarnetWayland::Event
      while LibGarnetWayland.next_event(@handle, pointerof(raw)) != 0
        translate(raw) { |event| yield event }
      end
      @close_requested = true unless open
      open && !@closed
    end

    def wait_events(timeout : Time::Span) : Nil
      return if @closed
      ms = timeout.total_milliseconds.round.to_i.clamp(0, Int32::MAX)
      LibGarnetWayland.wait(@handle, ms)
    end

    def wake_events : Nil
      LibGarnetWayland.wake(@handle) unless @closed || @handle.null?
    end

    def framebuffer_size : Tuple(Int32, Int32)
      return {0, 0} if @closed
      LibGarnetWayland.size(@handle, out _lw, out _lh, out fb_w, out fb_h)
      {fb_w, fb_h}
    end

    def logical_size : Tuple(Int32, Int32)
      return {0, 0} if @closed
      LibGarnetWayland.size(@handle, out lw, out lh, out _fb_w, out _fb_h)
      {lw, lh}
    end

    def focused? : Bool
      !@closed && LibGarnetWayland.focused(@handle) != 0
    end

    def iconified? : Bool
      false
    end

    def close_requested? : Bool
      @close_requested
    end

    def close_requested=(close_requested : Bool)
      @close_requested = close_requested
      LibGarnetWayland.set_close_requested(@handle, close_requested ? 1 : 0) unless @closed
    end

    def closed? : Bool
      @closed || @close_requested
    end

    def title=(title : String)
      LibGarnetWayland.set_title(@handle, title) unless @closed
    end

    def visible=(visible : Bool)
      # Wayland top-level visibility is managed by the compositor.
    end

    def cursor=(cursor : Garnet::Input::Cursor)
      LibGarnetWayland.set_cursor(@handle, map_cursor(cursor)) unless @closed
    end

    def clipboard : String?
      return if @closed
      raw = LibGarnetWayland.clipboard_get(@handle)
      return if raw.null?
      begin
        String.new(raw)
      ensure
        LibGarnetWayland.free(raw.as(Void*))
      end
    end

    def clipboard=(clipboard : String)
      LibGarnetWayland.clipboard_set(@handle, clipboard) unless @closed
    end

    def query_modifiers : Garnet::Input::Modifiers
      return Garnet::Input::Modifiers::None if @closed
      WaylandKeyMap.modifiers_from_bits(LibGarnetWayland.modifiers(@handle))
    end

    def mode=(mode : WindowMode) : WindowMode
      LibGarnetWayland.set_fullscreen(@handle, mode.windowed? ? 0 : 1) unless @closed
      mode
    end

    def toggle_maximize : Nil
      LibGarnetWayland.toggle_maximize(@handle) unless @closed
    end

    def minimize : Nil
      LibGarnetWayland.minimize(@handle) unless @closed
    end

    def begin_drag : Nil
      LibGarnetWayland.begin_drag(@handle) unless @closed
    end

    def native_handles : NativeHandles
      NativeHandles.new(
        wl_display: @closed ? Pointer(Void).null : LibGarnetWayland.display(@handle),
        wl_surface: @closed ? Pointer(Void).null : LibGarnetWayland.surface(@handle),
        vulkan_extensions: ["VK_KHR_surface", "VK_KHR_wayland_surface"],
      )
    end

    def make_gl_context_current : Nil
      raise UnsupportedError.new("Wayland window has no OpenGL/EGL context") if LibGarnetWayland.gl_make_current(@handle) == 0
    end

    def detach_gl_context : Nil
      LibGarnetWayland.gl_detach(@handle) unless @closed
    end

    def swap_gl_buffers : Nil
      raise UnsupportedError.new("Wayland window has no OpenGL/EGL context") if LibGarnetWayland.gl_swap(@handle) == 0
    end

    def gl_swap_interval=(interval : Int32) : Int32
      LibGarnetWayland.gl_swap_interval(@handle, interval) unless @closed
      interval
    end

    def close : Nil
      return if @closed
      @closed = true
      LibGarnetWayland.close(@handle) unless @handle.null?
      @handle = Pointer(Void).null
    end

    private def map_cursor(cursor : Garnet::Input::Cursor) : Int32
      case cursor
      in .arrow?             then 0
      in .hand?              then 1
      in .text?              then 2
      in .crosshair?         then 3
      in .resize_horizontal? then 4
      in .resize_vertical?   then 5
      in .move?              then 6
      in .forbidden?         then 7
      in .hidden?            then 8
      end
    end

    private def translate(raw : LibGarnetWayland::Event, & : WindowEvent ->) : Nil
      case raw.kind
      when 1
        tr = raw.state != 0 ? Garnet::Input::Transition::Press : Garnet::Input::Transition::Release
        yield WindowEvent.key(WaylandKeyMap.key(raw.code), tr, WaylandKeyMap.modifiers_from_bits(raw.modifiers))
      when 2
        text = String.new(raw.text.to_unsafe)
        yield WindowEvent.text(text) unless text.empty?
      when 3
        yield WindowEvent.mouse_move(raw.x, raw.y, raw.dx, raw.dy)
      when 4
        if btn = WaylandKeyMap.mouse_button(raw.code)
          yield WindowEvent.mouse_button(btn, raw.state != 0, raw.x, raw.y, WaylandKeyMap.modifiers_from_bits(raw.modifiers))
        end
      else
        translate_window_event(raw) { |event| yield event }
      end
    end

    private def translate_window_event(raw : LibGarnetWayland::Event, & : WindowEvent ->) : Nil
      case raw.kind
      when  5 then yield WindowEvent.mouse_scroll(raw.x, raw.y, raw.dx, raw.dy)
      when  6 then yield WindowEvent.cursor_enter(raw.state != 0)
      when  7 then yield WindowEvent.focus(raw.state != 0)
      when  8 then yield WindowEvent.resize(raw.width, raw.height, raw.fb_width, raw.fb_height)
      when  9 then emit_drop_uris(raw.x, raw.y) { |event| yield event }
      when 10 then @close_requested = true; yield WindowEvent.close_requested
      end
    end

    private def emit_drop_uris(x : Float32, y : Float32, & : WindowEvent ->) : Nil
      ptr = LibGarnetWayland.take_drop_uris(@handle)
      return if ptr.null?
      payload = begin
        String.new(ptr)
      ensure
        LibGarnetWayland.free(ptr.as(Void*))
      end
      paths = WaylandKeyMap.parse_uri_list(payload)
      yield WindowEvent.drop_files(paths, x, y) unless paths.empty?
    end
  end

  # Scoped `WindowHost` opening a first-party Wayland window on Linux.
  class WaylandHost
    include WindowHost

    def self.open(options : WindowOptions, & : WaylandWindow ->)
      window = WaylandWindow.new(options)
      begin
        yield window
      ensure
        window.close
      end
    end

    def open(options : WindowOptions, & : Window ->)
      WaylandHost.open(options) { |window| yield window }
    end
  end
end
