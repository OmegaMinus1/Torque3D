# meshoptimizer 1.3 (MIT, Arseny Kapoulkine): the vertex cache, vertex fetch and simplifier sources only
file(GLOB MESHOPTIMIZER_SOURCES "*.cpp")
add_library(meshoptimizer STATIC ${MESHOPTIMIZER_SOURCES})
target_include_directories(meshoptimizer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(meshoptimizer PROPERTIES POSITION_INDEPENDENT_CODE ON)
