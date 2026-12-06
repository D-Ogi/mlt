add_library(mltkdenlive MODULE
  factory.c
  filter_boxblur.c
  filter_freeze.c
  filter_posterize_time.c
  filter_wave.c
  producer_framebuffer.c
  transition_displacement_map.c
  transition_compound_blur.c
  transition_set_matte.c
  transition_compound_arithmetic.c
  transition_calculations.c
  transition_difference_matte.c
  transition_cc_glass.c
  transition_texturize.c
  transition_cc_image_wipe.c
)

file(GLOB YML "*.yml")
add_custom_target(Other_kdenlive_Files SOURCES
  ${YML}
)
include(GenerateExportHeader)
generate_export_header(mltkdenlive)
target_compile_options(mltkdenlive PRIVATE ${MLT_COMPILE_OPTIONS})
target_include_directories(mltkdenlive PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(mltkdenlive PRIVATE mlt)
if(MSVC)
  target_link_libraries(mltkdenlive PRIVATE PThreads4W::PThreads4W)
else()
  target_link_libraries(mltkdenlive PRIVATE m)
endif()

set_target_properties(mltkdenlive PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${MLT_MODULE_OUTPUT_DIRECTORY}")

install(TARGETS mltkdenlive LIBRARY DESTINATION ${MLT_INSTALL_MODULE_DIR})

install(FILES
  filter_boxblur.yml
  filter_freeze.yml
  filter_posterize_time.yml
  filter_wave.yml
  producer_framebuffer.yml
  transition_displacement_map.yml
  transition_compound_blur.yml
  transition_set_matte.yml
  transition_compound_arithmetic.yml
  transition_calculations.yml
  transition_difference_matte.yml
  transition_cc_glass.yml
  transition_texturize.yml
  transition_cc_image_wipe.yml
  DESTINATION ${MLT_INSTALL_DATA_DIR}/kdenlive
)
