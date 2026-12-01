#pragma once
#include <spirv_reflect.h>
#ifdef GIBOX_VK_SPIRV_VALIDATION
#include <spirv-tools/libspirv.hpp>
#endif
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace ms::vkshader::regex {

enum Effect : unsigned { Bloom=1, Outline=2, OutlineFlipped=3 };
inline constexpr unsigned maskBinding=69,outlineBinding=70,paramsBinding=120;
inline constexpr unsigned emissiveChannel=1u<<1,bloomChannel=1u<<2;

// Operands for GLSL.std.450. The import ID is read from the module.
constexpr unsigned sqrtOp=31,minOp=37,maxOp=40,clampOp=43;
struct Instruction {
 const uint32_t* words;
 unsigned length;
 uint32_t operator[](size_t operand)const{return operand<length?words[operand]:0;}
 bool is(SpvOp op,unsigned count)const{return (words[0]&0xffff)==unsigned(op)&&length==count;}
 std::string_view name(size_t at)const{
  if(at>=length)return {};
  const auto* data=reinterpret_cast<const char*>(words+at);
  const auto* last=static_cast<const char*>(std::memchr(data,0,(length-at)*4));
  return last?std::string_view(data,size_t(last-data)):std::string_view{};
 }
};

struct Patch {
 const std::vector<uint32_t>& source;
 std::vector<Instruction> instructions;
 std::map<uint32_t,Instruction> variables,pointers,constants;
 std::map<uint32_t,std::map<unsigned,uint32_t>> decorations;
 std::map<std::pair<uint32_t,unsigned>,std::string_view> members;
 uint32_t main=0,glsl=0,floatType=0,boolType=0,vec4=0,vec3=0,vec2=0;
 uint32_t mainTex=0,output=0,colorOutput=0,integer=0,zero=0,one=0,zeroFloat=0,oneFloat=0;
 size_t types=0,function=0,sample=0;
 uint32_t bounds;
 std::vector<uint32_t> annotations,declarations;
 std::map<size_t,std::vector<uint32_t>> after;
 std::map<size_t,std::pair<unsigned,uint32_t>> replace;

 explicit Patch(const std::vector<uint32_t>& code,std::string_view entry):source(code),bounds(code.size()>3?code[3]:0){
  if(code.size()<5||code[0]!=0x07230203u||code[1]>=0x00010400u||!bounds||bounds>1u<<21)
   throw std::runtime_error("ShaderRegex 需要可验证的 SPIR-V 1.0–1.3 模块");
  for(size_t at=5;at<code.size();){
   const auto count=code[at]>>16;
   if(!count||count>code.size()-at)throw std::runtime_error("ShaderRegex SPIR-V 指令长度无效");
   instructions.push_back({code.data()+at,count});at+=count;
  }
  unsigned entries=0;
  for(size_t i=0;i<instructions.size();i++){
   const auto& x=instructions[i];
   if((x[0]&0xffff)==SpvOpEntryPoint){
    ++entries;
    if(x[1]==SpvExecutionModelFragment&&x.name(3)==entry)main=x[2];
   }
   if(x.is(SpvOpTypeFloat,3)&&x[2]==32)floatType=x[1];
   if(x.is(SpvOpTypeBool,2))boolType=x[1];
   if(x.is(SpvOpTypeInt,4)&&x[2]==32&&x[3]==1)integer=x[1];
   if((x[0]&0xffff)==SpvOpExtInstImport&&x.name(2)=="GLSL.std.450")glsl=x[1];
   if((x[0]&0xffff)==SpvOpName&&x.name(2)=="_MainTex")mainTex=x[1];
   if((x[0]&0xffff)==SpvOpMemberName)members.emplace(std::make_pair(x[1],x[2]),x.name(3));
   if(x.is(SpvOpDecorate,4))decorations[x[1]].emplace(x[2],x[3]);
   if(x.is(SpvOpTypePointer,4))pointers.emplace(x[1],x);
   if(x.is(SpvOpConstant,4))constants.emplace(x[2],x);
   if(x.is(SpvOpVariable,4)||x.is(SpvOpVariable,5))variables.emplace(x[2],x);
   const auto op=x[0]&0xffff;
   if(!types&&op>=SpvOpTypeVoid&&op<=SpvOpTypeForwardPointer)types=i;
   if(!function&&x.is(SpvOpFunction,5))function=i;
  }
  if(entries!=1||!main||!types||!function||!glsl||!floatType||!integer||!mainTex)
   throw std::runtime_error("ShaderRegex 找不到唯一片元入口、纹理或标量类型");
  for(const auto& x:instructions)if(x.is(SpvOpTypeVector,4)&&x[2]==floatType){
   if(x[3]==2){vec2=x[1];}
   if(x[3]==3){vec3=x[1];}
   if(x[3]==4){vec4=x[1];}
  }
  for(const auto& [id,x]:constants)if(x[1]==integer){
   if(x[3]==0){zero=id;}
   if(x[3]==1){one=id;}
  }else if(x[1]==floatType){
   if(x[3]==0){zeroFloat=id;}
   if(x[3]==0x3f800000){oneFloat=id;}
  }
  for(const auto& [id,x]:variables){
   if(x[3]!=SpvStorageClassOutput||valueType(id,SpvStorageClassOutput)!=vec4)continue;
   if(decorated(id,SpvDecorationLocation)==0){colorOutput=id;}
   if(auto location=decorated(id,SpvDecorationLocation);location==1){output=id;}
  }
  const auto texType=valueType(mainTex,SpvStorageClassUniformConstant);
  if(!texType||!vec2||!vec3||!vec4||!zero||!one||!colorOutput||decorated(mainTex,SpvDecorationDescriptorSet)!=0)
   throw std::runtime_error("ShaderRegex 原始材质资源或输出接口不符");
  for(size_t i=function+1;i<instructions.size();i++){
   const auto& x=instructions[i];
   if(x.is(SpvOpLoad,4)&&x[3]==mainTex&&x[1]==texType){
    for(size_t j=i+1;j<instructions.size();j++){
     const auto& y=instructions[j];
     if(y.is(SpvOpLabel,2)||y.is(SpvOpFunctionEnd,1))break;
     if((y[0]&0xffff)==SpvOpImageSampleImplicitLod&&y[1]==vec4&&y[3]==x[2]){sample=j;break;}
    }
    if(sample)break;
   }
  }
  if(!sample||instructions[function][2]!=main)
   throw std::runtime_error("ShaderRegex 找不到原版颜色图采样的 UV");
 }

 unsigned decorated(uint32_t id,unsigned tag)const{
  const auto record=decorations.find(id);
  if(record==decorations.end())return ~0u;
  const auto value=record->second.find(tag);
  return value==record->second.end()?~0u:value->second;
 }
 uint32_t valueType(uint32_t variable,SpvStorageClass storage)const{
  const auto v=variables.find(variable);if(v==variables.end()||v->second[3]!=unsigned(storage))return 0;
  const auto p=pointers.find(v->second[1]);return p==pointers.end()?0:p->second[3];
 }
 bool constant(uint32_t id,uint32_t bits,uint32_t type=0)const{
  const auto found=constants.find(id);
  return found!=constants.end()&&found->second[3]==bits&&(!type||found->second[1]==type);
 }
 bool member(const Instruction& x,std::string_view name,unsigned componentCount=0)const{
  if(!x.is(SpvOpAccessChain,5)||decorated(x[3],SpvDecorationDescriptorSet)!=1)return false;
  const auto field=constants.find(x[4]);
  const auto p=pointers.find(x[1]);
  if(field==constants.end()||p==pointers.end()||p->second[2]!=SpvStorageClassUniform||
     (componentCount==4&&p->second[3]!=vec4)||(componentCount==3&&p->second[3]!=vec3)||
     (componentCount==1&&p->second[3]!=floatType))return false;
  auto found=members.find({valueType(x[3],SpvStorageClassUniform),field->second[3]});
  return found!=members.end()&&found->second==name;
 }
 static void emit(std::vector<uint32_t>& out,SpvOp op,std::initializer_list<uint32_t> args){
  out.push_back(uint32_t((args.size()+1)<<16)|uint32_t(op));
  out.insert(out.end(),args);
 }
 uint32_t id(){return bounds++;}

 size_t enabledBranch(size_t field)const{
  if(field+10>=instructions.size())return 0;
  const auto* input=instructions.data()+field;
  if(!input[1].is(SpvOpLoad,4)||input[1][3]!=input[0][2]||
     !input[2].is(SpvOpFOrdLessThan,5)||!constant(input[2][3],0,floatType)||input[2][4]!=input[1][2])return 0;
  size_t next=3;
  uint32_t condition=input[2][2];
  if(input[next].is(SpvOpLoad,4)){
   const auto* test=input+next;
   if(!test[1].is(SpvOpCompositeInsert,6)||test[1][3]!=condition||test[1][4]!=test[0][2]||
      !test[2].is(SpvOpStore,3)||test[2][1]!=test[0][3]||test[2][2]!=test[1][2]||
      !test[3].is(SpvOpLoad,4)||test[3][3]!=test[2][1]||
      !test[4].is(SpvOpCompositeExtract,5)||test[4][3]!=test[3][2]||test[4][4]!=test[1][5])return 0;
   condition=test[4][2];next+=5;
  }else if(input[next].is(SpvOpStore,3)){
   const auto* test=input+next;
   if(test[0][2]!=condition||!test[1].is(SpvOpLoad,4)||test[1][3]!=test[0][1])return 0;
   condition=test[1][2];next+=2;
  }
  return input[next].is(SpvOpSelectionMerge,3)&&input[next+1].is(SpvOpBranchConditional,4)&&
         input[next+1][1]==condition?field+next+1:0;
 }

 // Both native branches clamp bloom and square-root encode it into the same stored alpha.
 // Identify that alpha by the final store to location 1, then verify the native uniform branch.
 std::vector<std::pair<size_t,size_t>> bloomSites()const{
  if(!output)return {};
  uint32_t packed=0;size_t final=0;
  for(size_t i=sample+1;i+1<instructions.size();i++){
   const auto& load=instructions[i];const auto& store=instructions[i+1];
   if(load.is(SpvOpLoad,4)&&load[1]==vec4&&store.is(SpvOpStore,3)&&store[1]==output&&store[2]==load[2]){
    if(packed)return {};
    packed=load[3];final=i;
   }
  }
  if(!packed||valueType(packed,SpvStorageClassPrivate)!=vec4)return {};
  size_t enabled=0,scale=0;
  std::vector<std::pair<size_t,size_t>> sites;
  std::vector<uint32_t> alphaPointers;
  for(size_t i=sample+1;i<final;i++){
   const auto& x=instructions[i];
   if(member(x,"_EnableEmissionBloom",1)){if(enabled)return {};enabled=i;}
   if(member(x,"_EmissionBloomScale",1)){if(scale)return {};scale=i;}
   if(x.is(SpvOpAccessChain,5)&&x[3]==packed&&constant(x[4],3)){alphaPointers.push_back(x[2]);}
  }
  if(!enabled||scale<=enabled||final-scale>350)return {};
  const auto branch=enabledBranch(enabled);
  if(!branch||branch+2!=scale||!instructions[branch+1].is(SpvOpLabel,2)||instructions[branch+1][1]!=instructions[branch][2])return {};
  size_t split=0;
  for(size_t i=scale+1;i<final;i++)if(instructions[i].is(SpvOpLabel,2)&&instructions[i][1]==instructions[branch][3]){
   split=i;break;
  }
  if(!split)return {};
  for(size_t i=scale+1;i+7<final;i++){
   const auto& clamp=instructions[i];
   if(!clamp.is(SpvOpExtInst,8)||clamp[1]!=floatType||clamp[3]!=glsl||clamp[4]!=clampOp||
      !constant(clamp[6],0,floatType)||!constant(clamp[7],0x3f800000,floatType))continue;
   size_t next=i+1;
   if(instructions[next].is(SpvOpAccessChain,5))++next;
   const size_t saveAt=next;
   const auto& save=instructions[next++];
   if(!save.is(SpvOpStore,3)||save[2]!=clamp[2])continue;
   const auto& base=instructions[i-1];
   if(!base.is(SpvOpLoad,4)||base[2]!=clamp[5]||base[3]!=save[1]){
    // The native compiler may build separate access chains for the same scalar in a vector.
    if(i<2||next!=i+3||!base.is(SpvOpLoad,4)||base[2]!=clamp[5])continue;
    const auto& ptr=instructions[i-2];const auto& dest=instructions[i+1];
    if(!ptr.is(SpvOpAccessChain,5)||base[3]!=ptr[2]||save[1]!=dest[2]||ptr[3]!=dest[3]||ptr[4]!=dest[4])continue;
   }
   if(instructions[next].is(SpvOpAccessChain,5))++next;
   const auto& load=instructions[next++];const auto& sqrt=instructions[next++];
   const auto& ptr=instructions[next++];const auto& store=instructions[next];
   if(!load.is(SpvOpLoad,4)||!sqrt.is(SpvOpExtInst,6)||sqrt[3]!=glsl||sqrt[4]!=sqrtOp||sqrt[5]!=load[2]||
      !ptr.is(SpvOpAccessChain,5)||ptr[3]!=packed||!constant(ptr[4],3)||
      !store.is(SpvOpStore,3)||store[1]!=ptr[2]||store[2]!=sqrt[2])continue;
   if(load[3]!=save[1]){
    const auto& from=instructions[next-4];const auto& dest=instructions[i+1];
    if(!dest.is(SpvOpAccessChain,5)||!from.is(SpvOpAccessChain,5)||from[2]!=load[3]||
       from[3]!=dest[3]||from[4]!=dest[4])continue;
   }
   const size_t beforeLoad=instructions[i-2].is(SpvOpAccessChain,5)?i-2:i-1;
   if(beforeLoad<scale+4)continue;
   auto previous=beforeLoad-1;
   if(!instructions[previous].is(SpvOpStore,3)||previous<2)continue;
   const auto saveBase=instructions[previous--];
   if(instructions[previous].is(SpvOpAccessChain,5)){
    const auto& dest=instructions[previous--];
    const auto& from=instructions[beforeLoad];
    if(saveBase[1]!=dest[2]||!from.is(SpvOpAccessChain,5)||from[3]!=dest[3]||from[4]!=dest[4])continue;
   }else if(saveBase[1]!=base[3])continue;
   const auto& normalize=instructions[previous];
   if(!normalize.is(SpvOpFMul,5)||normalize[2]!=saveBase[2]||!constant(normalize[4],0x3d4ccccd,floatType))continue;
   if(i<split&&(previous!=scale+2||!instructions[scale+1].is(SpvOpLoad,4)||
      instructions[scale+1][3]!=instructions[scale][2]||normalize[3]!=instructions[scale+1][2]))continue;
   sites.emplace_back(i,saveAt);
  }
  if(alphaPointers.size()!=2||sites.size()!=2||sites[0].first>=split||sites[1].first<=split)return {};
  return sites;
 }

 bool binary(const Instruction& x,SpvOp op,uint32_t type,uint32_t a,uint32_t b)const{
  return x.is(op,5)&&x[1]==type&&((x[3]==a&&x[4]==b)||(x[3]==b&&x[4]==a));
 }
 bool load(const Instruction& x,uint32_t type,uint32_t pointer)const{
  return x.is(SpvOpLoad,4)&&x[1]==type&&x[3]==pointer;
 }
 static bool store(const Instruction& x,uint32_t pointer,uint32_t value){
  return x.is(SpvOpStore,3)&&x[1]==pointer&&x[2]==value;
 }
 bool extractRgb(const Instruction& x,uint32_t value)const{
  return x.is(SpvOpVectorShuffle,8)&&x[1]==vec3&&x[3]==value&&x[4]==value&&
         x[5]<x[6]&&x[6]<x[7]&&x[7]<4;
 }
 static bool sameLanes(const Instruction& x,const Instruction& y){
  return x[5]==y[5]&&x[6]==y[6]&&x[7]==y[7];
 }
 bool insertRgb(const Instruction& x,uint32_t original,uint32_t rgb,const Instruction& lanes)const{
  if(!x.is(SpvOpVectorShuffle,9)||x[1]!=vec4||x[3]!=original||x[4]!=rgb)return false;
  unsigned component=0;
  for(unsigned lane=0;lane<4;lane++){
   unsigned expected=lane;
   if(component<3&&lanes[5+component]==lane){
    expected=4+component;
    ++component;
   }
   if(x[5+lane]!=expected)return false;
  }
  return component==3;
 }

 struct EmissionSite {
  size_t selected=0,outputWrite=0;
  uint32_t factor=0,guard=0,lit=0,nativeDifference=0;
  unsigned operand=4;
  size_t lightingWeight=0;
 };

 // Locate lit + (emissive - lit) * factor and the branches selecting that color or lit.
 EmissionSite emissionBlend(size_t at,uint32_t factorVariable)const{
  const auto* p=instructions.data()+at;
  if(!load(p[0],floatType,factorVariable)||!p[1].is(SpvOpCompositeConstruct,6)||p[1][1]!=vec3||
     p[1][3]!=p[0][2]||p[1][4]!=p[0][2]||p[1][5]!=p[0][2])return {};
  const auto difference=p[2][3],lit=p[5][3];
  if(difference==lit||valueType(difference,SpvStorageClassPrivate)!=vec4||valueType(lit,SpvStorageClassPrivate)!=vec4||
     !load(p[2],vec4,difference)||!extractRgb(p[3],p[2][2])||
     !binary(p[4],SpvOpFMul,vec3,p[1][2],p[3][2])||!load(p[5],vec4,lit)||!extractRgb(p[6],p[5][2])||
     !binary(p[7],SpvOpFAdd,vec3,p[4][2],p[6][2])||!load(p[8],vec4,difference)||
     !insertRgb(p[9],p[8][2],p[7][2],p[3])||!store(p[10],difference,p[9][2]))return {};

  // The compiler packs the RGB lanes into private vec4 registers. Verify the subtraction
  // that populated the difference register before using it to reduce native emission.
  const auto* q=p-9;
  const bool negatedFirst=q[2].is(SpvOpFNegate,4);
  const auto* other=q+(negatedFirst?3:2);
  const auto& negate=q[negatedFirst?2:4];
  if(!q[0].is(SpvOpLoad,4)||q[0][1]!=vec4||!extractRgb(q[1],q[0][2])||
     !other[0].is(SpvOpLoad,4)||other[0][1]!=vec4||!extractRgb(other[1],other[0][2])||
     !negate.is(SpvOpFNegate,4)||negate[1]!=vec3||!binary(q[5],SpvOpFAdd,vec3,negate[2],
      negate[3]==q[1][2]?other[1][2]:q[1][2])||!load(q[6],vec4,difference)||
     !insertRgb(q[7],q[6][2],q[5][2],p[3])||!store(q[8],difference,q[7][2]))return {};
  const auto* subtracted=negate[3]==q[1][2]?q:other;
  if(negate[3]!=subtracted[1][2]||subtracted[0][3]!=lit||!sameLanes(subtracted[1],p[6]))return {};

  const auto joined=p[17][1],merge=p[12][1];
  if(!p[11].is(SpvOpLoad,4)||p[11][1]!=boolType||!p[12].is(SpvOpSelectionMerge,3)||
     !p[13].is(SpvOpBranchConditional,4)||p[13][1]!=p[11][2]||
     !p[14].is(SpvOpLabel,2)||p[14][1]!=p[13][2]||!load(p[15],vec4,difference)||
     !extractRgb(p[16],p[15][2])||!sameLanes(p[16],p[3])||!store(p[17],joined,p[16][2])||
     !p[18].is(SpvOpBranch,2)||p[18][1]!=merge||!p[19].is(SpvOpLabel,2)||p[19][1]!=p[13][3]||
     !load(p[20],vec4,lit)||!extractRgb(p[21],p[20][2])||!sameLanes(p[21],p[6])||!store(p[22],joined,p[21][2])||
     !p[23].is(SpvOpBranch,2)||p[23][1]!=merge||!p[24].is(SpvOpLabel,2)||p[24][1]!=merge||
     !load(p[25],vec3,joined)||
     !p[26].is(SpvOpLoad,4)||p[26][1]!=vec4||!p[27].is(SpvOpVectorShuffle,9)||p[27][1]!=vec4||
     p[27][3]!=p[26][2]||p[27][4]!=p[25][2]||p[27][5]!=4||p[27][6]!=5||p[27][7]!=6||p[27][8]!=3||
     !store(p[28],p[26][3],p[27][2]))return {};
  return {at+25,at+27,p[0][2],p[11][2],p[6][2],p[3][2]};
 }

 EmissionSite emissionSite()const{
  EmissionSite found;
  for(size_t i=sample+39;i+6<instructions.size();i++){
   const auto* p=instructions.data()+i;
   if(!member(p[0],"_EmissionStrengthLerp",1))continue;
   const auto factor=p[-4][3],tmp=p[-1][1];
   if(valueType(factor,SpvStorageClassPrivate)!=floatType||!load(p[-4],floatType,factor)||
      !p[-3].is(SpvOpFNegate,4)||p[-3][1]!=floatType||p[-3][3]!=p[-4][2]||
      !p[-2].is(SpvOpFAdd,5)||p[-2][1]!=floatType||p[-2][3]!=p[-3][2]||
      !constant(p[-2][4],0x3f800000,floatType)||
      !store(p[-1],tmp,p[-2][2])||!load(p[1],floatType,p[0][2])||!load(p[2],floatType,tmp)||
      !binary(p[3],SpvOpFMul,floatType,p[1][2],p[2][2])||!load(p[4],floatType,factor)||
      !binary(p[5],SpvOpFAdd,floatType,p[3][2],p[4][2])||!store(p[6],tmp,p[5][2]))continue;
   for(size_t candidate=std::max(sample+10,i>200?i-200:0);candidate+28<i-4;candidate++){
    const auto site=emissionBlend(candidate,factor);
    if(!site.selected)continue;
    if(found.selected)return {};
    found=site;
    // Some variants reuse the same temporary for unrelated material calculations.
    // Verify that this value still controls the character ambient-light branch.
    for(size_t j=i+7;j+3<std::min(i+64,instructions.size());++j){
     const auto* use=instructions.data()+j;
     if(use[0].is(SpvOpLabel,2)||(use[0].is(SpvOpStore,3)&&use[0][1]==tmp))break;
     if(load(use[0],floatType,tmp)&&use[1].is(SpvOpFOrdLessThan,5)&&use[1][4]==use[0][2]&&
        use[2].is(SpvOpStore,3)&&use[2][2]==use[1][2]&&member(use[3],"_ES_CharacterAmbientLightOn",1)){
      found.lightingWeight=i+5;
      break;
     }
    }
   }
  }
  return found;
 }

 struct ColorRead {
  uint32_t value=0,pointer=0;
  const Instruction* lanes=nullptr;
  bool same(const ColorRead& other)const{
   if(!value||!other.value||pointer!=other.pointer)return false;
   return lanes?other.lanes&&sameLanes(*lanes,*other.lanes):!other.lanes;
  }
 };
 ColorRead readColor(size_t& at)const{
  const auto& read=instructions[at++];
  if(!read.is(SpvOpLoad,4))return {};
  if(read[1]==vec3)return {read[2],read[3],nullptr};
  if(read[1]!=vec4||at==instructions.size()||!extractRgb(instructions[at],read[2]))return {};
  const auto& lanes=instructions[at++];
  return {lanes[2],read[3],&lanes};
 }
 // In the single-target HDR pass the same native blend feeds RGB along with an independent
 // Fresnel term. Prove the path from the material emission uniforms to that output.
 EmissionSite forwardEmissionSite() {
  if(output||!zeroFloat||!oneFloat)return {};
  for(size_t i=sample+2;i+42<instructions.size();i++){
   const auto* p=instructions.data()+i;
   if(!member(p[0],"_EmissionColor_MHY",3)||!load(p[1],vec3,p[0][2])||
      !member(p[5],"_EmissionScaler",1)||!load(p[6],floatType,p[5][2])||
      !p[7].is(SpvOpCompositeConstruct,6)||p[7][1]!=vec3||
      p[7][3]!=p[6][2]||p[7][4]!=p[6][2]||p[7][5]!=p[6][2])continue;
   const auto previous=instructions[i-1].is(SpvOpVectorShuffle,8)?i-2:i-1;
   auto read=previous;
   const auto base=readColor(read);
   const auto tinted=p[3][1];
   if(!base.value||read!=i||!binary(p[2],SpvOpFMul,vec3,base.value,p[1][2])||
      !store(p[3],tinted,p[2][2])||!load(p[4],vec3,tinted)||
      !binary(p[8],SpvOpFMul,vec3,p[4][2],p[7][2]))continue;
   auto at=i+9;
   if(!base.same(readColor(at)))continue;
   const auto& negate=instructions[at++];
   const auto differenceBase=instructions[at-2][2];
   if(!negate.is(SpvOpFNegate,4)||negate[1]!=vec3||negate[3]!=differenceBase)continue;
   const auto& diff=instructions[at++];
   if(!binary(diff,SpvOpFAdd,vec3,p[8][2],negate[2])||!store(instructions[at++],tinted,diff[2]))continue;
   const auto factorAt=at;
   const auto& nativeFactor=instructions[at++];
   const auto& spread=instructions[at++];
   if(!nativeFactor.is(SpvOpLoad,4)||spread[1]!=vec3||spread[3]!=nativeFactor[2]||spread[4]!=nativeFactor[2])continue;
   const bool scalar=nativeFactor[1]==floatType&&spread.is(SpvOpCompositeConstruct,6)&&spread[5]==nativeFactor[2];
   const bool packed=nativeFactor[1]==vec3&&spread.is(SpvOpVectorShuffle,8)&&spread[5]==0&&spread[6]==0&&spread[7]==0;
   if((!scalar&&!packed)||!load(instructions[at],vec3,tinted)||
      !binary(instructions[at+1],SpvOpFMul,vec3,spread[2],instructions[at][2]))continue;
   const auto weighted=instructions[at+1][2];at+=2;
   const auto lit=readColor(at);
   if(!base.same(lit)||!binary(instructions[at],SpvOpFAdd,vec3,weighted,lit.value))continue;
   const auto color=instructions[at++][2],mixed=instructions[at][1];
   if(!store(instructions[at++],mixed,color))continue;
   const auto* q=instructions.data()+at;
   if(!load(q[0],boolType,q[0][3])||!q[1].is(SpvOpSelectionMerge,3)||!q[2].is(SpvOpBranchConditional,4)||
      q[2][1]!=q[0][2]||!q[3].is(SpvOpLabel,2)||q[3][1]!=q[2][2]||!load(q[4],vec3,mixed)||
      !store(q[5],q[5][1],q[4][2])||!q[6].is(SpvOpBranch,2)||q[6][1]!=q[1][1]||
      !q[7].is(SpvOpLabel,2)||q[7][1]!=q[2][3])continue;
   at+=8;
   if(!base.same(readColor(at))||!store(instructions[at],q[5][1],instructions[at-1][2])||
      !instructions[at+1].is(SpvOpBranch,2)||instructions[at+1][1]!=q[1][1]||
      !instructions[at+2].is(SpvOpLabel,2)||instructions[at+2][1]!=q[1][1]||
      !load(instructions[at+3],vec3,q[5][1]))continue;
   const auto selected=at+3;
   auto write=selected+1;
   if(lit.lanes){
    const auto& packedColor=instructions[write+1];
    if(!load(instructions[write],vec4,lit.pointer)||!packedColor.is(SpvOpVectorShuffle,9)||packedColor[1]!=vec4||
       packedColor[3]!=instructions[write][2]||packedColor[4]!=instructions[selected][2]||
       packedColor[5]!=4||packedColor[6]!=5||packedColor[7]!=6||packedColor[8]!=3||
       !store(instructions[write+2],lit.pointer,packedColor[2]))continue;
    write+=2;
   }else if(!store(instructions[write],lit.pointer,instructions[selected][2]))continue;
   bool reachesOutput=false;
   for(size_t end=write+1;end+4<instructions.size();end++){
    const auto& x=instructions[end];
    if(x.is(SpvOpLabel,2)||(x.is(SpvOpStore,3)&&x[1]==lit.pointer))break;
    auto readAt=end;
    const auto rgb=readColor(readAt);
    if(!rgb.value||rgb.pointer!=lit.pointer||readAt+3>=instructions.size())continue;
    const auto* tail=instructions.data()+readAt;
    if(tail[0].is(SpvOpFAdd,5)&&tail[0][1]==vec3&&(tail[0][3]==rgb.value||tail[0][4]==rgb.value)&&
       load(tail[1],vec4,colorOutput)&&tail[2].is(SpvOpVectorShuffle,9)&&tail[2][3]==tail[1][2]&&tail[2][4]==tail[0][2]&&
       tail[2][5]==4&&tail[2][6]==5&&tail[2][7]==6&&tail[2][8]==3&&store(tail[3],colorOutput,tail[2][2])){
     reachesOutput=true;break;
    }
   }
   if(!reachesOutput)continue;
   auto factor=nativeFactor[2];
   if(packed){
    factor=id();
    emit(after[factorAt],SpvOpCompositeExtract,{floatType,factor,nativeFactor[2],0});
   }
   return {selected,lit.lanes?write-1:write,factor,q[0][2],lit.value,diff[2],lit.lanes?4u:2u};
  }
  return {};
 }

 void patchEmission(const EmissionSite& site,uint32_t pixel,uint32_t params,bool forward){
  auto& code=after[site.selected];
  const auto mask=id(),strength=id(),amount=id(),original=id(),sum=id(),clamped=id(),active=id(),adjusted=id();
  auto& sampling=after[sample];
  emit(sampling,SpvOpCompositeExtract,{floatType,mask,pixel,1});
  emit(sampling,SpvOpCompositeExtract,{floatType,strength,params,1});
  emit(sampling,SpvOpFMul,{floatType,amount,mask,strength});
  emit(sampling,SpvOpFOrdNotEqual,{boolType,active,amount,zeroFloat});
  emit(code,SpvOpSelect,{floatType,original,site.guard,site.factor,zeroFloat});
  emit(code,SpvOpFAdd,{floatType,sum,original,amount});
  emit(code,SpvOpExtInst,{floatType,clamped,glsl,clampOp,sum,zeroFloat,oneFloat});
  emit(code,SpvOpSelect,{floatType,adjusted,active,clamped,original});

  // The forward pass can add emissive radiance directly. The deferred pass packs a material
  // color, so only replace the lit fraction of that color. Negative changes reduce native emission.
  const auto delta=id(),increase=id(),decrease=id(),added=id(),removed=id(),change=id(),color=id();
  emit(code,SpvOpFSub,{floatType,delta,adjusted,original});
  emit(code,SpvOpExtInst,{floatType,increase,glsl,maxOp,delta,zeroFloat});
  emit(code,SpvOpExtInst,{floatType,decrease,glsl,minOp,delta,zeroFloat});
  auto difference=site.lit;
  if(!forward){
   const auto diffuse=instructions[sample][2],albedo=id();
   difference=id();
   emit(code,SpvOpVectorShuffle,{vec3,albedo,diffuse,diffuse,0,1,2});
   emit(code,SpvOpFSub,{vec3,difference,albedo,site.lit});
  }
  emit(code,SpvOpVectorTimesScalar,{vec3,added,difference,increase});
  emit(code,SpvOpVectorTimesScalar,{vec3,removed,site.nativeDifference,decrease});
  emit(code,SpvOpFAdd,{vec3,change,added,removed});
  emit(code,SpvOpFAdd,{vec3,color,instructions[site.selected][2],change});
  replace.emplace(site.outputWrite,std::make_pair(site.operand,color));
  // The deferred pass separately mixes the material color with character ambient lighting.
  // Keep its native weight for unmasked pixels, including values outside [0,1].
  if(site.lightingWeight){
   const auto weight=instructions[site.lightingWeight][2];
   const auto combined=id(),limited=id(),selected=id();
   auto& lighting=after[site.lightingWeight];
   emit(lighting,SpvOpFAdd,{floatType,combined,weight,amount});
   emit(lighting,SpvOpExtInst,{floatType,limited,glsl,clampOp,combined,zeroFloat,oneFloat});
   emit(lighting,SpvOpSelect,{floatType,selected,active,limited,weight});
   replace.emplace(site.lightingWeight+1,std::make_pair(2,selected));
  }
 }

 // Shader compiler's two-branch material selection: both branches fill a vec3 temporary.
 std::pair<size_t,uint32_t> colorJoin(size_t start,uint32_t fallback)const{
  const auto end=std::min(start+64,instructions.size());
  for(size_t i=start;i+11<end;i++){
   const auto* p=instructions.data()+i;
   if(!p[0].is(SpvOpLabel,2)||!p[1].is(SpvOpLoad,4)||p[1][1]!=vec3||!p[2].is(SpvOpStore,3)||p[2][2]!=p[1][2]||
      !p[3].is(SpvOpBranch,2)||!p[4].is(SpvOpLabel,2)||!p[5].is(SpvOpLoad,4)||p[5][1]!=vec3||
      !p[6].is(SpvOpStore,3)||p[6][1]!=p[2][1]||p[6][2]!=p[5][2]||(p[1][3]!=fallback&&p[5][3]!=fallback)||
      !p[7].is(SpvOpBranch,2)||p[7][1]!=p[3][1]||!p[8].is(SpvOpLabel,2)||p[8][1]!=p[3][1]||
      !p[9].is(SpvOpLoad,4)||p[9][1]!=vec3||p[9][3]!=p[2][1]||!p[10].is(SpvOpStore,3)||p[10][2]!=p[9][2]||
      valueType(p[10][1],SpvStorageClassPrivate)!=vec3)continue;
   return {i+10,p[10][1]};
  }
  return {};
 }
 size_t outlineSite()const{
  size_t found=0;
  for(size_t i=sample+1;i+8<instructions.size();i++){
   const auto* p=instructions.data()+i;
   if(!member(p[0],"_OutlineColor",4)||!p[1].is(SpvOpLoad,4)||p[1][3]!=p[0][2]||
      !p[2].is(SpvOpVectorShuffle,8)||p[2][1]!=vec3||p[2][3]!=p[1][2]||p[2][4]!=p[1][2]||
      p[2][5]!=0||p[2][6]!=1||p[2][7]!=2||!p[6].is(SpvOpFMul,5)||p[6][3]!=p[2][2]||
      !p[7].is(SpvOpStore,3)||p[7][2]!=p[6][2]||valueType(p[7][1],SpvStorageClassPrivate)!=vec3)continue;
   const auto first=colorJoin(i+8,p[7][1]);if(!first.first)continue;
   const auto last=colorJoin(first.first+1,first.second);if(!last.first)continue;
   if(found)return {};
   found=last.first;
  }
  return found;
 }

 std::vector<uint32_t> build(unsigned effect,unsigned set,unsigned* channels=nullptr,bool hdr=false){
  const auto bloom=effect==Bloom&&!hdr?bloomSites():std::vector<std::pair<size_t,size_t>>{};
  auto emission=!bloom.empty()?emissionSite():EmissionSite{};
  const bool forward=effect==Bloom&&hdr;
  if(forward){emission=forwardEmissionSite();}
  const auto outline=effect==Outline||effect==OutlineFlipped?outlineSite():0;
  if(bloom.empty()&&!outline&&!emission.selected)return {};
  const auto imageType=valueType(mainTex,SpvStorageClassUniformConstant);
  const auto texture=id(),image=id(),pixel=id();
  const auto binding=outline?outlineBinding:maskBinding;
  emit(annotations,SpvOpDecorate,{texture,SpvDecorationDescriptorSet,set});
  emit(annotations,SpvOpDecorate,{texture,SpvDecorationBinding,binding});
  emit(declarations,SpvOpVariable,{variables.at(mainTex)[1],texture,SpvStorageClassUniformConstant});
  auto& sampling=after[sample];
  emit(sampling,SpvOpLoad,{imageType,image,texture});
  if(outline){
   uint32_t type=0;
   for(const auto& x:instructions)if(x.is(SpvOpTypeVector,4)&&x[2]==integer&&x[3]==2){type=x[1];break;}
   if(!type){type=id();emit(declarations,SpvOpTypeVector,{type,integer,2});}
   const auto offset=id(),color=id();
   uint32_t vertical=one;
   if(effect==OutlineFlipped){
    for(const auto& [key,value]:constants)if(value[1]==integer&&value[3]==UINT32_MAX){vertical=key;break;}
    if(vertical==one){vertical=id();emit(declarations,SpvOpConstant,{integer,vertical,UINT32_MAX});}
   }
   emit(declarations,SpvOpConstantComposite,{type,offset,one,vertical});
   emit(sampling,SpvOpImageSampleImplicitLod,{vec4,pixel,image,instructions[sample][4],SpvImageOperandsConstOffsetMask,offset});
   emit(sampling,SpvOpVectorShuffle,{vec3,color,pixel,pixel,0,1,2});
   replace.emplace(outline,std::make_pair(2,color));
  }else{
   emit(sampling,SpvOpImageSampleImplicitLod,{vec4,pixel,image,instructions[sample][4]});
   const auto structure=id(),blockPointer=id(),params=id(),ptr=id(),tune=id();
   uint32_t vecPointer=0;
   for(const auto& [key,item]:pointers)if(item[2]==SpvStorageClassUniform&&item[3]==vec4){vecPointer=key;break;}
   if(!vecPointer){vecPointer=id();emit(declarations,SpvOpTypePointer,{vecPointer,SpvStorageClassUniform,vec4});}
   emit(annotations,SpvOpDecorate,{params,SpvDecorationDescriptorSet,set});
   emit(annotations,SpvOpDecorate,{params,SpvDecorationBinding,paramsBinding});
   emit(annotations,SpvOpDecorate,{structure,SpvDecorationBlock});
   emit(annotations,SpvOpMemberDecorate,{structure,0,SpvDecorationOffset,0});
   emit(declarations,SpvOpTypeStruct,{structure,vec4});
   emit(declarations,SpvOpTypePointer,{blockPointer,SpvStorageClassUniform,structure});
   emit(declarations,SpvOpVariable,{blockPointer,params,SpvStorageClassUniform});
   emit(sampling,SpvOpAccessChain,{vecPointer,ptr,params,zero});
   emit(sampling,SpvOpLoad,{vec4,tune,ptr});
   if(emission.selected){patchEmission(emission,pixel,tune,forward);}
   uint32_t delta=0;
   if(!bloom.empty()){
    const auto scale=id(),blue=id();delta=id();
    emit(sampling,SpvOpCompositeExtract,{floatType,scale,tune,2});
    emit(sampling,SpvOpCompositeExtract,{floatType,blue,pixel,2});
    emit(sampling,SpvOpFMul,{floatType,delta,blue,scale});
   }
   for(const auto& [clamp,store]:bloom){
    const auto sum=id(),clamped=id();
    const auto& original=instructions[clamp];
    emit(after[clamp],SpvOpFAdd,{floatType,sum,original[2],delta});
    emit(after[clamp],SpvOpExtInst,{floatType,clamped,glsl,clampOp,sum,original[6],original[7]});
    replace.emplace(store,std::make_pair(2,clamped));
   }
  }
  std::vector<uint32_t> code(source.begin(),source.begin()+5);
  code[3]=bounds;
  for(size_t i=0;i<instructions.size();i++){
   if(i==types){code.insert(code.end(),annotations.begin(),annotations.end());}
   if(i==function){code.insert(code.end(),declarations.begin(),declarations.end());}
   const auto& x=instructions[i];const auto begin=code.size();
   code.insert(code.end(),x.words,x.words+x.length);
   if(const auto edit=replace.find(i);edit!=replace.end()){code[begin+edit->second.first]=edit->second.second;}
   if(const auto tail=after.find(i);tail!=after.end()){code.insert(code.end(),tail->second.begin(),tail->second.end());}
  }
#ifdef GIBOX_VK_SPIRV_VALIDATION
  spvtools::SpirvTools validator(SPV_ENV_VULKAN_1_1);
  if(!validator.Validate(code))throw std::runtime_error("修改后的 ShaderRegex SPIR-V 未通过 Vulkan 校验");
#endif
  if(channels){*channels=(emission.selected?emissiveChannel:0)|(!bloom.empty()?bloomChannel:0);}
  return code;
 }
};

} // namespace ms::vkshader::regex
