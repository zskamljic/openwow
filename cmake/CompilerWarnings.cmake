# openwow_target_warnings(<target>) — the project-wide warning set.
#
# The C++-only warnings sit behind a COMPILE_LANGUAGE:CXX generator expression, so targets that
# also compile C (the vendored Lua) do not emit "valid for C++/ObjC++ but not for C" for every
# C source file.
function(openwow_target_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive-)
        if(OPENWOW_WERROR)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow -Wnull-dereference -Wimplicit-fallthrough
            $<$<COMPILE_LANGUAGE:CXX>:-Wnon-virtual-dtor>
            $<$<COMPILE_LANGUAGE:CXX>:-Wcast-align>
            $<$<COMPILE_LANGUAGE:CXX>:-Woverloaded-virtual>)
        if(OPENWOW_WERROR)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()
