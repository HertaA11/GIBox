// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "migoto/engine.hpp"
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>
#include <optional>
#include <vector>

namespace ms {

struct UiPointer {
 unsigned width=0,height=0;
 float screenX=0,screenY=0,x=0,y=0;
 bool valid=false,mouse=false,visible=false;

 void apply(migoto::Engine& engine,unsigned renderWidth,unsigned renderHeight)const{
  auto& host=engine.host;
  if(renderWidth&&renderHeight){host["res_width"]=float(renderWidth);host["res_height"]=float(renderHeight);}
  host["window_width"]=float(width?width:renderWidth);host["window_height"]=float(height?height:renderHeight);
  host["cursor_showing"]=valid&&mouse&&visible?1.f:0.f;
  if(valid&&width&&height){
   host["cursor_screen_x"]=screenX;host["cursor_screen_y"]=screenY;
   host["cursor_window_x"]=x;host["cursor_window_y"]=y;
   host["cursor_x"]=x/float(width);host["cursor_y"]=y/float(height);
  }else{
   for(const auto* name:{"cursor_screen_x","cursor_screen_y","cursor_window_x","cursor_window_y","cursor_x","cursor_y"}){
    host.erase(name);
   }
  }
 }
};

class UiInput {
 struct Edge {uint64_t number;double time;migoto::Buttons buttons;bool reset=false;};
 std::mutex mutex;
 std::deque<Edge> recent;
 migoto::Buttons buttons;
 UiPointer pointer;
 uint64_t sequence=0;
 uint64_t focus=0;
 static constexpr size_t capacity=128;
 static double clock(){return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();}
 void remember(bool reset=false){
  if(recent.size()==capacity)recent.pop_front();
  recent.push_back({++sequence,clock(),buttons,reset});
 }
public:
 struct Frame {
  UiPointer pointer;
  std::vector<Edge> changes;
  migoto::Buttons held;
  bool lost=false;
  double time=0;
  void dispatch(migoto::Engine& engine)const{
   if(lost){engine.physicalInput({},time,true);}
   for(const auto& change:changes){engine.physicalInput(change.buttons,change.time,change.reset);}
   engine.physicalInput(held,time);
  }
 };
 std::atomic<bool> capture{false};
 void captureIfCurrent(uint64_t epoch,bool active){
  std::lock_guard<std::mutex> lock(mutex);
  if(!active||epoch==focus){capture.store(active,std::memory_order_release);}
 }
 void key(unsigned code,bool pressed){
  if(!code||code>=buttons.size())return;
  std::lock_guard<std::mutex> lock(mutex);
  if(buttons[code]!=pressed){buttons[code]=pressed;remember();}
 }
 void window(unsigned width,unsigned height){
  std::lock_guard<std::mutex> lock(mutex);
  if(pointer.width!=width||pointer.height!=height){pointer.valid=false;}
  pointer.width=width;pointer.height=height;
 }
 void motion(float sx,float sy,float x,float y,bool mouse,bool visible){
  if(!std::isfinite(sx)||!std::isfinite(sy)||!std::isfinite(x)||!std::isfinite(y))return;
  std::lock_guard<std::mutex> lock(mutex);
  pointer.screenX=sx;pointer.screenY=sy;pointer.x=x;pointer.y=y;
  pointer.valid=true;pointer.mouse=mouse;pointer.visible=visible;
 }
 void reset(){
  std::lock_guard<std::mutex> lock(mutex);
  ++focus;pointer.valid=false;buttons.reset();remember(true);
  capture.store(false,std::memory_order_release);
 }
 UiPointer position(uint64_t& epoch){
  std::lock_guard<std::mutex> lock(mutex);
  epoch=focus;
  return pointer;
 }
 Frame frame(uint64_t& seen){
  std::lock_guard<std::mutex> lock(mutex);
  Frame result;result.pointer=pointer;result.held=buttons;result.time=clock();
  if(!recent.empty()){
   result.lost=seen+1<recent.front().number;
   for(const auto& edge:recent){if(edge.number>seen)result.changes.push_back(edge);}
  }
  seen=sequence;
  return result;
 }
};
inline UiInput& uiInput(){static UiInput input;return input;}

} // namespace ms
