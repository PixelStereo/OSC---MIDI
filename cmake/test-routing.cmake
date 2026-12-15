# Windows GUI executables may not have a console. Report their exact test result.
execute_process(COMMAND "${APP}" --self-test --portable RESULT_VARIABLE result)
if(NOT result STREQUAL "0")
  message(FATAL_ERROR "Routing self-test returned ${result}. See Bridge::verify in main.cpp.")
endif()
