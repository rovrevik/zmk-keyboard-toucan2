# Mouse reports are built only for the central, same gate as hid.c.
if(CONFIG_ZMK_SPLIT_ROLE_CENTRAL OR NOT CONFIG_ZMK_SPLIT)
  zephyr_library()
  zephyr_library_include_directories(${APPLICATION_SOURCE_DIR}/include)
  zephyr_library_sources(src/input_processor_tap_drag.c)
  zephyr_library_sources(src/input_processor_cursor_accel.c)
endif()
