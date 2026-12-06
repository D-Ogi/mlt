find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Widgets Svg SvgWidgets Sql)

set(CMAKE_AUTOMOC ON)
include(GenerateExportHeader)

add_library(mltmapclip MODULE
  factory.cpp
  producer_mapclip.cpp
  filter_mapclip.cpp
  mapclip_render.cpp
  tile_math.cpp
  tile_cache.cpp
  tile_fetcher.cpp
  map_compositor.cpp
  overlay_renderer.cpp
  tile_provider.cpp
  hillshade.cpp
  natural_earth.cpp
  vector_layer.cpp
)

generate_export_header(mltmapclip)
target_compile_options(mltmapclip PRIVATE ${MLT_COMPILE_OPTIONS})
target_include_directories(mltmapclip PRIVATE ${CMAKE_CURRENT_BINARY_DIR})

target_link_libraries(mltmapclip PRIVATE
  mlt
  mlt++
  Threads::Threads
  Qt6::Core
  Qt6::Gui
  Qt6::Network
  Qt6::Widgets
  Qt6::Svg
  Qt6::SvgWidgets
  Qt6::Sql
)

if(MSVC)
  target_link_libraries(mltmapclip PRIVATE PThreads4W::PThreads4W)
endif()

if(WIN32)
  target_link_libraries(mltmapclip PRIVATE shell32 ole32)
endif()

set_target_properties(mltmapclip PROPERTIES
  LIBRARY_OUTPUT_DIRECTORY "${MLT_MODULE_OUTPUT_DIRECTORY}")

install(TARGETS mltmapclip LIBRARY DESTINATION ${MLT_INSTALL_MODULE_DIR})

install(FILES
  producer_mapclip.yml
  filter_mapclip.yml
  DESTINATION ${MLT_INSTALL_DATA_DIR}/mapclip
)

install(FILES
  data/ne_110m_admin_0.geojson
  data/ne_50m_admin_0.geojson
  DESTINATION ${MLT_INSTALL_DATA_DIR}/mapclip/data
)
