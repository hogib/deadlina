# SPDX-License-Identifier: GPL-3.0-or-later
#
# lina_dsp: the sound of LINA's own devices (docs/design/17-built-in-devices.md), one
# implementation for the built-in devices and, later, for the standalone plugins. Standard
# library only: no Qt, JUCE or Tracktion include path reaches this target, and it knows
# nothing of the engine or the document.
lina_add_library(lina_dsp
  SOURCES
    denormals.cpp
    device_runner.cpp
    devices.cpp
    gain_stereo.cpp
    levels.cpp
    parameter.cpp)
