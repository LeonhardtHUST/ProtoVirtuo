# Compile the same standalone skill files clients can install into the MCP server.
# Keep the frontmatter intentionally simple. The contract test checks the wire
# text against the source files, including the full body after the frontmatter.
set(PV_SKILL_ROWS "")
foreach(skill IN ITEMS protovirtuo circuit-design breadboard-layout circuit-simulation
                       circuit-debugging pcb-workflow component-library assembly-bundle)
  set(path "${CMAKE_CURRENT_SOURCE_DIR}/skills/${skill}/SKILL.md")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
  file(READ "${path}" markdown)
  if(NOT markdown MATCHES "^---\nname: ${skill}\ndescription: ([^\n]+)\n---\n(.*)$")
    message(FATAL_ERROR "Expected name and one-line description in ${path}")
  endif()
  set(description "${CMAKE_MATCH_1}")
  string(STRIP "${CMAKE_MATCH_2}" body)
  string(FIND "${markdown}" ")pvskill\"" delimiter)
  if(NOT delimiter EQUAL -1)
    message(FATAL_ERROR "Reserved raw string delimiter in ${path}")
  endif()
  string(APPEND PV_SKILL_ROWS "    {\"${skill}\", R\"pvskill(${description})pvskill\", R\"pvskill(${body})pvskill\"},\n")
endforeach()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/agent_skills.inc"
     CONTENT "@PV_SKILL_ROWS@" @ONLY)
set_property(SOURCE src/mcp.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}/generated")
