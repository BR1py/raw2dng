set(revision "unknown")
set(state "unknown")
set(origin "unavailable")

# Only inspect this checkout, never an enclosing project's repository.
if(EXISTS ".git")
  find_package(Git QUIET)
  if(Git_FOUND)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short=12 HEAD
      RESULT_VARIABLE result OUTPUT_VARIABLE head OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(result EQUAL 0)
      set(revision "${head}")
      execute_process(COMMAND "${GIT_EXECUTABLE}" status --porcelain --untracked-files=normal
        RESULT_VARIABLE result OUTPUT_VARIABLE changes)
      if(result EQUAL 0)
        if(changes STREQUAL "")
          set(state "clean")
        else()
          set(state "modified")
        endif()
      endif()
    endif()

    execute_process(COMMAND "${GIT_EXECUTABLE}" remote get-url origin
      OUTPUT_VARIABLE url OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    # Omit local paths, credentials, query strings and fragments.
    if(url MATCHES "^(https?://|ssh://|git://)([^/@]*@)?([A-Za-z0-9._:-]+/[A-Za-z0-9._~/-]+)([?#].*)?$")
      set(origin "${CMAKE_MATCH_1}${CMAKE_MATCH_3}")
    elseif(url MATCHES "^git@[A-Za-z0-9.-]+:[A-Za-z0-9._~/-]+$")
      set(origin "${url}")
    endif()
  endif()
endif()

file(CONFIGURE OUTPUT "${HEADER}" CONTENT [=[
#define RAW2DNG_REVISION "@revision@"
#define RAW2DNG_STATE "@state@"
#define RAW2DNG_ORIGIN "@origin@"
]=] @ONLY NEWLINE_STYLE UNIX)
