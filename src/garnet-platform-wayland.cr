require "garnet-platform"
require "./garnet-platform-wayland/keymap"
{% if flag?(:linux) %}
  require "./garnet-platform-wayland/window"
{% end %}
