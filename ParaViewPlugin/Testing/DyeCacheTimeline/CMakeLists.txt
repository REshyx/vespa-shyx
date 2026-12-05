cmake_minimum_required(VERSION 3.20)
project(VESPADyeCacheTimelineWidgetTest LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
find_package(ParaView REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Widgets)
add_executable(TestDyeCacheTimelineWidget TestDyeCacheTimelineWidget.cxx)
target_link_libraries(TestDyeCacheTimelineWidget PRIVATE
  ParaView::pqApplicationComponents ParaView::RemotingViews Qt6::Widgets)
if(MSVC)
  target_compile_options(TestDyeCacheTimelineWidget PRIVATE /utf-8)
endif()
enable_testing()
set(VESPA_PLUGIN "" CACHE FILEPATH "Rebuilt VESPAPlugin DLL to test")
if(VESPA_PLUGIN)
  add_test(NAME DyeCacheTimelineWidget
    COMMAND TestDyeCacheTimelineWidget "${VESPA_PLUGIN}"
            "${CMAKE_CURRENT_BINARY_DIR}/dye-cache-timeline.png")
  set_tests_properties(DyeCacheTimelineWidget PROPERTIES
    PASS_REGULAR_EXPRESSION "DYE_CACHE_TIMELINE_PASS:")
endif()
