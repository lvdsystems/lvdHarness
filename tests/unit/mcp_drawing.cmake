# SPDX-License-Identifier: Apache-2.0
# AI-07: lvdharness-cli mcp renders a drawing sheet as an MCP image and writes files only inside the project folder.
# Arguments: -DCLI=<lvdharness-cli> -DPROJECT=<file.lvdhp> -DSESSION=<file.jsonl>
execute_process(COMMAND ${CLI} mcp ${PROJECT} INPUT_FILE ${SESSION} OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "lvdharness-cli mcp failed (${rc}): ${err}")
endif()
foreach(needle "Sheet 3 of " "assembly drawing" "\"type\":\"image\"" "\"mimeType\":\"image/png\"" "\"data\":\"iVBORw0KGgo"
               "inside the project folder" "\"isError\":true")
  string(FIND "${out}" "${needle}" at)
  if(at EQUAL -1)
    string(SUBSTRING "${out}" 0 2000 head)
    message(FATAL_ERROR "missing ${needle} in:\n${head}")
  endif()
endforeach()
