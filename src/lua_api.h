// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Genoxd
// lagbgone, the Lua interface (the engine's functions in the table the Lua side gets), as the other parts may use it.
#ifndef LAGB_LUA_API_H
#define LAGB_LUA_API_H
#include "core.h"

namespace {
// the engine's functions, by the names the Lua calls them; the list ends at the entry without a name
extern const luaL_Reg lua_api_functions_[];
// Puts every function of the list, which ends at the entry without a name, into the table on top of the stack.
void lua_api_set_functions(lua_State* L, const luaL_Reg* list);
}  // namespace

#if LAGB_DEBUG
namespace {
// read by the debug files: debug_command.inl prints the haze pass's check by the name the Lua reads it by
const char* lua_api_haze_layer_answer_name();
}  // namespace
#endif
#endif
