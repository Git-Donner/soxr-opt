# SoX Resampler Library       Copyright (c) 2007-16 robs@users.sourceforge.net
# Licence for this file: LGPL v2.1                  See LICENCE for details.

# Sets CMAKE_SYSTEM_PROCESSOR for cross-compiling.

macro (set_system_processor)
  if (CMAKE_CROSSCOMPILING)
    # A cached empty or unknown value is still DEFINED after unset().
    if ("${CMAKE_SYSTEM_PROCESSOR}" STREQUAL "" OR "${CMAKE_SYSTEM_PROCESSOR}" STREQUAL "unknown")
      include (CheckCSourceCompiles)
      set (CPU_LINES
        "#if defined __aarch64__ || defined __arm64__ || defined _M_ARM64 /*\;aarch64\;*/"
        "#if defined __x86_64__ || defined _M_X64  /*\;x86_64\;*/"
        "#if defined __i386__   || defined _M_IX86 /*\;x86_32\;*/"
        "#if defined __arm__    || defined _M_ARM  /*\;arm\;*/"
        )
      foreach (CPU_LINE ${CPU_LINES})
        string (CONCAT CPU_SOURCE "${CPU_LINE}" "
        int main() {return 0;}
        #endif
        ")
        unset (SYSTEM_PROCESSOR_DETECTED CACHE)
        check_c_source_compiles ("${CPU_SOURCE}" SYSTEM_PROCESSOR_DETECTED)
        if (SYSTEM_PROCESSOR_DETECTED)
          # Replace only the placeholder, after the compiler identified the target.
          unset (CMAKE_SYSTEM_PROCESSOR CACHE)
          list (GET CPU_LINE 1 CMAKE_SYSTEM_PROCESSOR)
          message (STATUS "CMAKE_SYSTEM_PROCESSOR is ${CMAKE_SYSTEM_PROCESSOR}")
          break ()
        endif ()
      endforeach ()
    endif ()

    # N.B. Will not overwrite existing cache variable:
    set (CMAKE_SYSTEM_PROCESSOR "${CMAKE_SYSTEM_PROCESSOR}"
      CACHE STRING "Target system processor")
  endif ()
endmacro ()
