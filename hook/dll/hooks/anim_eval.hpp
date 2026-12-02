#pragma once

#include <string_view>

namespace owhook {

// Runs the client's track samplers on fixed inputs and logs the results (OW_TRACE_ANIM_EVAL, anim_eval.cpp).
void runAnimEval(std::string_view where);

} // namespace owhook
