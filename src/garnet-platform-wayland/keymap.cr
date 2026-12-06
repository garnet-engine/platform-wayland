require "uri"

module Garnet::Platform
  # Maps Linux evdev keycodes (`<linux/input-event-codes.h>`), pointer button
  # codes (`BTN_LEFT = 0x110`, ...), Wayland modifier bitmasks, and
  # `text/uri-list` drop payloads to neutral `Garnet::Input` values.
  module WaylandKeyMap
    alias K = Garnet::Input::Key

    EVDEV_MAP = {
      1 => K::Escape,
      2 => K::Num1, 3 => K::Num2, 4 => K::Num3, 5 => K::Num4, 6 => K::Num5,
      7 => K::Num6, 8 => K::Num7, 9 => K::Num8, 10 => K::Num9, 11 => K::Num0,
      12 => K::Minus, 13 => K::Equal, 14 => K::Backspace, 15 => K::Tab,
      16 => K::Q, 17 => K::W, 18 => K::E, 19 => K::R, 20 => K::T,
      21 => K::Y, 22 => K::U, 23 => K::I, 24 => K::O, 25 => K::P,
      26 => K::LeftBracket, 27 => K::RightBracket, 28 => K::Enter, 29 => K::LeftControl,
      30 => K::A, 31 => K::S, 32 => K::D, 33 => K::F, 34 => K::G,
      35 => K::H, 36 => K::J, 37 => K::K, 38 => K::L, 39 => K::Semicolon,
      40 => K::Apostrophe, 41 => K::GraveAccent, 42 => K::LeftShift, 43 => K::Backslash,
      44 => K::Z, 45 => K::X, 46 => K::C, 47 => K::V, 48 => K::B,
      49 => K::N, 50 => K::M, 51 => K::Comma, 52 => K::Period, 53 => K::Slash,
      54 => K::RightShift, 55 => K::KpMultiply, 56 => K::LeftAlt, 57 => K::Space,
      58 => K::CapsLock,
      59 => K::F1, 60 => K::F2, 61 => K::F3, 62 => K::F4, 63 => K::F5, 64 => K::F6,
      65 => K::F7, 66 => K::F8, 67 => K::F9, 68 => K::F10,
      69 => K::NumLock, 70 => K::ScrollLock,
      71 => K::Kp7, 72 => K::Kp8, 73 => K::Kp9, 74 => K::KpSubtract,
      75 => K::Kp4, 76 => K::Kp5, 77 => K::Kp6, 78 => K::KpAdd,
      79 => K::Kp1, 80 => K::Kp2, 81 => K::Kp3, 82 => K::Kp0, 83 => K::KpDecimal,
      87 => K::F11, 88 => K::F12,
      96 => K::KpEnter, 97 => K::RightControl, 98 => K::KpDivide, 99 => K::PrintScreen,
      100 => K::RightAlt, 102 => K::Home, 103 => K::Up, 104 => K::PageUp,
      105 => K::Left, 106 => K::Right, 107 => K::End, 108 => K::Down,
      109 => K::PageDown, 110 => K::Insert, 111 => K::Delete, 117 => K::KpEqual,
      119 => K::Pause, 125 => K::LeftSuper, 126 => K::RightSuper, 127 => K::Menu,
    }

    MOD_BITS = {
      {1, Garnet::Input::Modifiers::Shift},
      {2, Garnet::Input::Modifiers::Control},
      {4, Garnet::Input::Modifiers::Alt},
      {8, Garnet::Input::Modifiers::Super},
      {16, Garnet::Input::Modifiers::CapsLock},
      {32, Garnet::Input::Modifiers::NumLock},
    }

    def self.key(evdev_code : Int32) : Garnet::Input::Key
      EVDEV_MAP[evdev_code]? || K::Unknown
    end

    def self.modifiers_from_bits(bits : Int32) : Garnet::Input::Modifiers
      out_mods = Garnet::Input::Modifiers::None
      MOD_BITS.each { |(bit, flag)| out_mods |= flag if (bits & bit) != 0 }
      out_mods
    end

    # Linux evdev pointer button codes: BTN_LEFT=0x110, BTN_RIGHT=0x111, BTN_MIDDLE=0x112.
    def self.mouse_button(code : Int32) : Garnet::Input::MouseButton?
      case code
      when 0x110 then Garnet::Input::MouseButton::Left
      when 0x111 then Garnet::Input::MouseButton::Right
      when 0x112 then Garnet::Input::MouseButton::Middle
      when 0x113 then Garnet::Input::MouseButton::Back
      when 0x114 then Garnet::Input::MouseButton::Forward
      when 0x115 then Garnet::Input::MouseButton::Button6
      when 0x116 then Garnet::Input::MouseButton::Button7
      when 0x117 then Garnet::Input::MouseButton::Button8
      end
    end

    # Parses an RFC 2483 `text/uri-list` drop payload into local file paths.
    def self.parse_uri_list(payload : String) : Array(String)
      paths = [] of String
      payload.each_line do |raw_line|
        line = raw_line.strip
        next if line.empty? || line.starts_with?('#')
        if line.starts_with?("file://")
          uri = URI.parse(line)
          decoded = URI.decode(uri.path)
          paths << decoded unless decoded.empty?
        end
      end
      paths
    end
  end
end
