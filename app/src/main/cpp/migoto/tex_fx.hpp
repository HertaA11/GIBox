// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "ini.hpp"
#include <algorithm>
#include <string_view>

namespace migoto::texFx {

// Geometry shared by the importer and the Vulkan projection of the bundled TexFx
// driver. The latter supplies its native layer planner around this indexed draw.
inline std::string componentLists(bool vulkan){
 std::string ini="[CommandListComponent]\n";
 if(vulkan){
  ini+=R"ini(if $_1 != 0
    local $saved_layer_intent = $gibox_transparency
    local $saved_alpha = w69
    local $layer_requested = (ps-t69 !== null || $alpha)
    $gibox_transparency = $saved_layer_intent || $layer_requested
    if $layer_requested
        run = CommandListSetFlags
        w69 = $alpha
    endif
    run = CommandListDrawFromVars
    $gibox_transparency = $saved_layer_intent
    w69 = $saved_alpha
    if $layer_requested
        $alpha = 0
        $back_render_supercide = 0
        $outline_mode_supercide = 0
        run = CommandListSetFlags
    endif
endif
)ini";
 }else{ini+="run = CommandListDrawFromVars\n";}
 ini+=R"ini(run = CommandListClearDrawArgs
[CommandListDrawFromVars]
local $_4 = INSTANCE_COUNT
$_4 = ($_4 == 0) + $_4
drawindexedinstanced = $_1, $_4, $_2, $_3, FIRST_INSTANCE
[CommandListClearDrawArgs]
$_1 = 0
$_2 = 0
$_3 = 0
)ini";
 for(const auto* name:{"C","Component","CN","CNat","ComponentNatlan"}){
  for(const auto* version:{"",".0",".1"}){
   if(std::string_view(name)=="Component"&&!*version)continue;
   const auto* target=std::string_view(name)=="C"&&std::string_view(version)==".1"?"Component.1":"Component";
   ini+="[CommandList"+std::string(name)+version+"]\nrun = CommandList"+target+'\n';
  }
 }
 return ini;
}

inline void addComponentGeometry(std::vector<IniFile>& files){
 const bool needed=std::any_of(files.begin(),files.end(),[](const IniFile& file){
  return lower(file.text).find("commandlist\\texfx\\")!=std::string::npos;
 });
 if(needed){
  files.push_back({"GIBox\\TexFxGeometry.ini","namespace = TexFx\n[Constants]\nglobal $_1\nglobal $_2\nglobal $_3\n"+componentLists(false),true});
 }
}

} // namespace migoto::texFx
