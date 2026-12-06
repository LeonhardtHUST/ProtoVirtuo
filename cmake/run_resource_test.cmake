# Each invocation keeps its own synthetic fixture files for troubleshooting.
foreach(required TEST_EXE TEST_FIXTURES SCRATCH_ROOT)
  if(NOT DEFINED ${required} OR NOT IS_ABSOLUTE "${${required}}")
    message(FATAL_ERROR "Missing absolute ${required}")
  endif()
endforeach()
string(RANDOM LENGTH 20 ALPHABET 0123456789abcdef run_id)
set(scratch "${SCRATCH_ROOT}/${run_id}")
if(EXISTS "${scratch}")
  message(FATAL_ERROR "Resource-test scratch collision at ${scratch}")
endif()
file(MAKE_DIRECTORY "${scratch}")
execute_process(COMMAND "${TEST_EXE}" "${TEST_FIXTURES}" "${scratch}"
  WORKING_DIRECTORY "${scratch}"
  TIMEOUT 30
  RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
  message(FATAL_ERROR "Resource test failed (${result}); scratch: ${scratch}")
endif()
