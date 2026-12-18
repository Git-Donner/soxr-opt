# SoX Resampler Library       Copyright (c) 2007-13 robs@users.sourceforge.net
# Licence for this file: LGPL v2.1                  See LICENCE for details.

math (EXPR quality "43 + (${bits} - 13) / 4")
set (ofile ${irate}-${orate}-${quality}.s32)

# Existing build trees pass directories instead of complete executable paths.
if (NOT EX_3 AND EXAMPLES_BIN)
  set (EX_3 "${EXAMPLES_BIN}3-options-input-fn")
endif ()
if (NOT BIN_CMP AND BIN)
  set (BIN_CMP "${BIN}vector-cmp")
endif ()
if (NOT EX_3 OR NOT BIN_CMP)
  message (FATAL_ERROR "Missing test programs. Pass EX_3 and BIN_CMP or EXAMPLES_BIN and BIN.")
endif ()

foreach (rate ${irate} ${orate})
  if (NOT EXISTS "${CMAKE_CURRENT_BINARY_DIR}/ref-${rate}.s32")
    message (FATAL_ERROR "Missing test vector ${CMAKE_CURRENT_BINARY_DIR}/ref-${rate}.s32")
  endif ()
endforeach ()

execute_process(COMMAND "${EX_3}" ${irate} ${orate} 1 2 2 ${quality} a
  INPUT_FILE "ref-${irate}.s32"
  OUTPUT_FILE "${ofile}"
  ERROR_VARIABLE test_error
  RESULT_VARIABLE test_result)

if (NOT "${test_result}" STREQUAL "0")
  message (FATAL_ERROR
    "Resampling failed (${test_result}) using ${EX_3} for ${irate} -> ${orate}\n${test_error}")
endif ()

set (percentageToCheck 98)
math (EXPR lenToCheck "${len} * ${percentageToCheck}")
string (REGEX REPLACE "(..)$" ".\\1" lenToCheck "${lenToCheck}") # Divide by 100

execute_process(COMMAND "${BIN_CMP}" "ref-${orate}.s32" "${ofile}"
  ${orate} ${lenToSkip} ${lenToCheck} ${bits}
  OUTPUT_VARIABLE test_output
  ERROR_VARIABLE test_error
  RESULT_VARIABLE test_result)

if (NOT "${test_result}" STREQUAL "0")
  message (FATAL_ERROR
    "Comparison failed (${test_result}) using ${BIN_CMP} for ${ofile}, required ${bits} bits\n"
    "${test_output}${test_error}")
else ()
  message (STATUS "${test_output}")
endif ()
