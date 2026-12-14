cmake_minimum_required(VERSION 3.20)
project(C12Recomp C CXX ASM_MASM RC)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

# C12_REGION: PAL (SCES-03364, gen/), USA (SCUS-94666, gen_usa/, c12_usa.exe) or RUS (SCES-03426, gen_rus/,
# c12_rus.exe). The runtime and mods keep PAL addresses; the other builds translate them (runtime/region.cpp,
# tables from tools/region_map.py).
set(C12_REGION "PAL" CACHE STRING "PAL, USA or RUS")
if(C12_REGION STREQUAL "USA")
    set(GEN_DIR ${CMAKE_SOURCE_DIR}/gen_usa)
    set(EXE_NAME c12_usa)
    add_compile_definitions(C12_USA=1)
elseif(C12_REGION STREQUAL "RUS")
    set(GEN_DIR ${CMAKE_SOURCE_DIR}/gen_rus)
    set(EXE_NAME c12_rus)
    add_compile_definitions(C12_RUS=1)
else()
    set(GEN_DIR ${CMAKE_SOURCE_DIR}/gen)
    set(EXE_NAME c12)
endif()
file(GLOB GEN_SRC CONFIGURE_DEPENDS ${GEN_DIR}/*.c)
file(GLOB RT_SRC CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/runtime/*.cpp)
file(GLOB IMGUI_SRC ${CMAKE_SOURCE_DIR}/third_party/imgui/*.cpp)

add_library(c12gen OBJECT ${GEN_SRC})
target_include_directories(c12gen PRIVATE ${CMAKE_SOURCE_DIR}/runtime ${GEN_DIR})
# generated code: optimise, no warnings noise, no stack checks
target_compile_options(c12gen PRIVATE /O2 /Ob1 /GS- /w /Gy)

add_executable(c12 ${RT_SRC} ${CMAKE_SOURCE_DIR}/runtime/ctxswitch.asm ${CMAKE_SOURCE_DIR}/runtime/c12.rc ${IMGUI_SRC} $<TARGET_OBJECTS:c12gen>)
target_include_directories(c12 PRIVATE ${CMAKE_SOURCE_DIR}/runtime ${CMAKE_SOURCE_DIR}/third_party/imgui)
target_compile_options(c12 PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/O2 /GS- /W3 /wd4244 /wd4267 /wd4996 /wd4018 /wd4554 /D_CRT_SECURE_NO_WARNINGS>)
# controllers: SDL3 (third_party/SDL3, zlib licence); SDL3.dll goes beside the exe
target_include_directories(c12 PRIVATE ${CMAKE_SOURCE_DIR}/third_party/SDL3/include)
target_link_libraries(c12 PRIVATE ${CMAKE_SOURCE_DIR}/third_party/SDL3/lib/SDL3.lib winmm d3d11 dxgi d3dcompiler ole32 user32 gdi32 comdlg32)
# GUI program (no console window on double-click); still a normal main()
# save states copy native stacks holding return addresses: c12.exe must always load at the same
# address (no ASLR) and the stacks are switched by hand (no CET shadow stack)
set_target_properties(c12 PROPERTIES OUTPUT_NAME ${EXE_NAME})
target_link_options(c12 PRIVATE /STACK:67108864 /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup /DYNAMICBASE:NO /CETCOMPAT:NO /PDBALTPATH:${EXE_NAME}.pdb)
# a copy next to c12.ini so it can simply be double-clicked from the project folder
add_custom_command(TARGET c12 POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:c12> ${CMAKE_SOURCE_DIR}/${EXE_NAME}.exe
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/third_party/SDL3/lib/SDL3.dll $<TARGET_FILE_DIR:c12>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/third_party/SDL3/lib/SDL3.dll ${CMAKE_SOURCE_DIR})
