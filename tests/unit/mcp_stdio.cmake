# SPDX-License-Identifier: Apache-2.0
# AI-02: lvdharness-cli mcp answers a session on standard input with one JSON reply per request on standard output.
# Arguments: -DCLI=<lvdharness-cli> -DPROJECT=<file.lvdhp> -DSESSION=<file.jsonl>
execute_process(COMMAND ${CLI} mcp ${PROJECT} INPUT_FILE ${SESSION} OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "lvdharness-cli mcp failed (${rc}): ${err}")
endif()
string(REGEX REPLACE "[^\n]" "" newlines "${out}")  # not a list: the replies contain ';'
string(LENGTH "${newlines}" n)
if(NOT n EQUAL 4)
  message(FATAL_ERROR "expected 4 replies (the notification gets none), got ${n}:\n${out}")
endif()
foreach(needle "\"protocolVersion\":\"2025-06-18\"" "\"name\":\"add_wires\"" "P1.1" "error(s)")
  string(FIND "${out}" "${needle}" at)
  if(at EQUAL -1)
    message(FATAL_ERROR "missing ${needle} in:\n${out}")
  endif()
endforeach()
