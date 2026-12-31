# MidasPinedra: CMake hook loaded right after Midas's project() call
# (cmake -DCMAKE_PROJECT_INCLUDE=<this file>). It changes the Midas build without editing any
# Midas file: once Midas's CMakeLists.txt has been read, mp_fixup() swaps the PC renderer for
# Pinedra's, points SDL2 at the Pinedra SDK and adds our link options. The x86-only flags in
# Midas's lists are dropped by the compiler wrapper (mp-cc), which also covers the asset
# commands that call the compiler directly.
#
# Inputs (cache variables set by mpbuild):
#   MP_OVERLAY   the overlay folder copied into the tree (port/pinedra)
#   MP_SDK       the Pinedra SDK
#   MP_TARGET    arm (the MiSTer), host (i686 reference runs) or x64 (this machine's SDL2 and
#                OpenGL, no SDK: the port's renderer on a desktop)

cmake_minimum_required(VERSION 3.19)

function(mp_fixup)
    if(NOT TARGET ge)
        message(FATAL_ERROR "MidasPinedra: Midas target 'ge' not found (unsupported Midas revision?)")
    endif()
    get_target_property(srcs ge SOURCES)
    # where SDL2 and GL come from: the Pinedra SDK, or the build machine for x64
    if(MP_TARGET STREQUAL "x64")
        set(_mp_inc /usr/include/SDL2)
        set(_mp_libdir "")
    else()
        set(_mp_inc ${MP_SDK}/include/SDL2 ${MP_SDK}/include)
        set(_mp_libdir ${MP_SDK}/lib)
    endif()
    if(GE_VIDEO)
        # Pinedra has no shaders: gfx_opengl.cpp (GLSL) goes, gfx_pinedra.cpp (GL 1.x fixed
        # function, texture env combine) comes. video.c names the backend gfx_opengl_api.
        list(FILTER srcs EXCLUDE REGEX "port/fast3d/gfx_(opengl|cc_glsl)\\.cpp$")
        # Midas 1.1.0 is written for SDL3; the SDK has SDL2. port/sdl3shim stands in for
        # <SDL3/SDL.h> and implements the SDL3 calls Midas makes on SDL2 (mp_sdl3.c).
        get_target_property(_mp_libs ge LINK_LIBRARIES)
        list(FILTER _mp_libs EXCLUDE REGEX "SDL3")
        set_property(TARGET ge PROPERTY LINK_LIBRARIES "${_mp_libs}")
        set_source_files_properties(${CMAKE_SOURCE_DIR}/port/src/video.c
            PROPERTIES COMPILE_DEFINITIONS "gfx_opengl_api=gfx_pinedra_api")
        # Our backend is a library of its own: Midas's include folders carry libultra's own
        # stdio.h/math.h, which hosted C++ must not see.
        add_library(mp_gfx STATIC
            ${CMAKE_SOURCE_DIR}/port/pinedra/gfx_pinedra.cpp
            ${CMAKE_SOURCE_DIR}/port/pinedra/gfx_pinedra_cc.cpp)
        set_target_properties(mp_gfx PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
        set_property(TARGET mp_gfx PROPERTY INCLUDE_DIRECTORIES
            ${CMAKE_SOURCE_DIR}/port/pinedra ${CMAKE_SOURCE_DIR}/port/fast3d
            ${_mp_inc})
        set_property(TARGET mp_gfx PROPERTY COMPILE_DEFINITIONS "")
        # The backend draws and never feeds the simulation: -O3 and float reassociation (which lets GCC
        # use NEON for floats on the A9) cost no determinism. NaN and infinity tests stay valid.
        target_compile_options(mp_gfx PRIVATE -O3 -g -fno-strict-aliasing -funsafe-math-optimizations -fno-math-errno)
        if(_mp_libdir)
            target_link_directories(mp_gfx PUBLIC ${_mp_libdir})
        endif()
        target_link_libraries(mp_gfx PUBLIC GL SDL2)
        target_link_libraries(ge mp_gfx)
        # The SDL3-on-SDL2 calls, also kept away from libultra's headers.
        add_library(mp_sdl3 STATIC ${CMAKE_SOURCE_DIR}/port/sdl3shim/mp_sdl3.c)
        set_property(TARGET mp_sdl3 PROPERTY INCLUDE_DIRECTORIES
            ${CMAKE_SOURCE_DIR}/port/sdl3shim ${_mp_inc})
        set_property(TARGET mp_sdl3 PROPERTY COMPILE_DEFINITIONS "")
        target_compile_options(mp_sdl3 PRIVATE -O2 -g)
        if(_mp_libdir)
            target_link_directories(mp_sdl3 PUBLIC ${_mp_libdir})
        endif()
        target_link_libraries(mp_sdl3 PUBLIC SDL2 pthread)
        target_link_libraries(ge mp_sdl3)
        # SDL2 and GL from the Pinedra SDK, never the build machine's (x64: the machine's).
        get_target_property(incs ge INCLUDE_DIRECTORIES)
        list(FILTER incs EXCLUDE REGEX "^/usr/include")
        list(PREPEND incs ${CMAKE_SOURCE_DIR}/port/sdl3shim)
        list(APPEND incs ${_mp_inc} ${CMAKE_SOURCE_DIR}/port/pinedra)
        set_property(TARGET ge PROPERTY INCLUDE_DIRECTORIES "${incs}")
        if(_mp_libdir)
            target_link_directories(ge PRIVATE ${_mp_libdir})
        endif()
        set_property(TARGET ge APPEND PROPERTY BUILD_RPATH "\$ORIGIN/lib")
    endif()
    set_property(TARGET ge PROPERTY SOURCES "${srcs}")
    target_link_options(ge PRIVATE -Wl,--wrap=portHitchSimSpan)
    # saves go to the SD card when written (overlay port/src/mp_savesync.c)
    target_link_options(ge PRIVATE -Wl,--wrap=fclose -Wl,--wrap=rename)
    if(GE_VIDEO)   # the per-frame hook (MP_FRAMES) exists only where frames are presented
        target_link_options(ge PRIVATE -Wl,--wrap=portHitchFrame)
    endif()
    # dladdr (the profiler's symbol names) is in libdl on the toolchains' glibc
    target_link_libraries(ge dl)
    # The renderer's interpreter is the hottest code on the ARM: -O3 without the frame pointer
    # (source options come after the target's -O2). Game code keeps Midas's own flags.
    if(GE_VIDEO AND MP_TARGET STREQUAL "arm")
        get_target_property(_mp_srcs ge SOURCES)
        foreach(_s IN LISTS _mp_srcs)
            if(_s MATCHES "port/fast3d/gfx_pc\\.cpp$")
                set_source_files_properties(${_s} TARGET_DIRECTORY ge PROPERTIES COMPILE_OPTIONS "-O3;-fomit-frame-pointer")
            endif()
        endforeach()
    endif()
    if(MP_EXTRA_LINK)
        target_link_options(ge PRIVATE ${MP_EXTRA_LINK})
    endif()
endfunction()

cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL mp_fixup)
