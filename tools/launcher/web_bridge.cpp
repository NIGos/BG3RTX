#include "web_bridge.h"
#include "version.h"
#include "ui_state.h"
#include "../../common/hotkeys.h"
#include <charconv>
#include <variant>
#include <climits>
#include <map>

namespace launcher::web {
namespace st = bg3::settings;
namespace {
using Atom = std::variant<std::string, int, bool>;
using Object = std::map<std::string, Atom>;
// Intents are a bounded flat JSON object, deliberately not a general document
// protocol. Reject duplicate fields, trailing data, nesting and fractional IDs.
struct Parser {
  const std::string& text; size_t at = 0;
  void ws() { while (at < text.size() && (text[at]==' '||text[at]=='\n'||text[at]=='\r'||text[at]=='\t')) ++at; }
  bool take(char c) { ws(); if(at==text.size()||text[at]!=c)return false; ++at;return true; }
  bool string(std::string& out) {
    if(!take('"'))return false;
    while(at<text.size()) {
      unsigned char c=text[at++]; if(c=='"')return true; if(c<32)return false;
      if(c!='\\'){out+=char(c);continue;} if(at==text.size())return false;
      c=text[at++];
      if(c=='"'||c=='\\'||c=='/')out+=char(c);
      else if(c=='n')out+='\n';else if(c=='r')out+='\r';else if(c=='t')out+='\t';
      else if(c=='b')out+='\b';else if(c=='f')out+='\f';
      else if(c=='u') {
        auto hex=[&](unsigned& n){n=0;for(int i=0;i<4;++i){if(at==text.size())return false;char h=text[at++];int v=h>='0'&&h<='9'?h-'0':h>='a'&&h<='f'?h-'a'+10:h>='A'&&h<='F'?h-'A'+10:-1;if(v<0)return false;n=n*16+v;}return true;};
        unsigned n;if(!hex(n))return false;
        if(n>=0xd800&&n<=0xdbff){if(at+2>text.size()||text.substr(at,2)!="\\u")return false;at+=2;unsigned lo;if(!hex(lo)||lo<0xdc00||lo>0xdfff)return false;n=0x10000+((n-0xd800)<<10)+lo-0xdc00;}
        else if(n>=0xdc00&&n<=0xdfff)return false;
        if(n<0x80)out+=char(n);else if(n<0x800){out+=char(0xc0|(n>>6));out+=char(0x80|(n&63));}
        else if(n<0x10000){out+=char(0xe0|(n>>12));out+=char(0x80|((n>>6)&63));out+=char(0x80|(n&63));}
        else{out+=char(0xf0|(n>>18));out+=char(0x80|((n>>12)&63));out+=char(0x80|((n>>6)&63));out+=char(0x80|(n&63));}
      } else return false;
    } return false;
  }
  bool parse(Object& out) {
    if(text.size()>65536||!take('{'))return false;if(take('}')){ws();return at==text.size();}
    do {std::string key;if(!string(key)||!take(':')||out.count(key))return false;ws();Atom val;
      if(at<text.size()&&text[at]=='"'){std::string s;if(!string(s))return false;val=s;}
      else if(text.compare(at,4,"true")==0){at+=4;val=true;}
      else if(text.compare(at,5,"false")==0){at+=5;val=false;}
      else{size_t start=at;if(at<text.size()&&text[at]=='-')++at;size_t digits=at;while(at<text.size()&&text[at]>='0'&&text[at]<='9')++at;if(at==digits||(at-digits>1&&text[digits]=='0'))return false;int n;auto r=std::from_chars(text.data()+start,text.data()+at,n);if(r.ec!=std::errc())return false;val=n;}
      out.emplace(key,val);if(out.size()>12)return false;
    }while(take(','));if(!take('}'))return false;ws();return at==text.size();
  }
};
template<class T> T get(const Object& o,const char* key,T fallback={}) {auto i=o.find(key);if(i==o.end())return fallback;auto p=std::get_if<T>(&i->second);return p?*p:fallback;}
std::string q(const std::string& s){std::string out="\"";constexpr char hex[]="0123456789abcdef";for(unsigned char c:s){if(c=='"'||c=='\\'){out+='\\';out+=char(c);}else if(c<32){out+="\\u00";out+=hex[c>>4];out+=hex[c&15];}else out+=char(c);}return out+'"';}
const char* b(bool value){return value?"true":"false";}
std::string strings(const std::vector<std::string>& values){std::string out="[";for(auto& x:values){if(out.size()>1)out+=",";out+=q(x);}return out+"]";}
std::string capability_requirements(unsigned mask, bool release = true) {
  const std::pair<unsigned,const char*> names[] = {
    {st::kCapRayQuery,"Hardware ray tracing"}, {st::kCapDlss,"Compatible NVIDIA RTX GPU with DLSS"},
    {st::kCapFg,"Frame Generation support"}, {st::kCapMfg,"Multi Frame Generation support"},
    {st::kCapOpacityMicromap,"opacity micromap support"},
    {st::kCapLinearSweptSpheres,"linear swept spheres support"},
    {st::kCapShaderInt64,"64-bit shader integers (shaderInt64)"},
    {st::kCapFragmentStores,"fragment shader stores (fragmentStoresAndAtomics)"},
    {st::kCapHairGrooms,"valid local hair groom files"}};
  std::string text;
  for (const auto& item:names) if(mask & item.first){if(!text.empty())text+="; ";text+=release?"Requires ":"needs ";
    if(!release&&item.first==st::kCapRayQuery)text+="hardware ray queries";
    else if(!release&&item.first==st::kCapDlss)text+="NVIDIA RTX DLSS";
    else if(!release&&item.first==st::kCapFg)text+="frame generation support";
    else if(!release&&item.first==st::kCapMfg)text+="multi-frame generation support";
    else text+=item.second;}
  return text;
}
// Release copy: short names, met hardware never shown, one entry per requirement.
const char* capability_name(unsigned cap){
  switch(cap){
    case st::kCapRayQuery:return "hardware ray tracing";
    case st::kCapDlss:return "an NVIDIA RTX GPU with DLSS";
    case st::kCapFg:return "Frame Generation support";
    case st::kCapMfg:return "Multi Frame Generation support";
    case st::kCapOpacityMicromap:return "opacity micromap support";
    case st::kCapLinearSweptSpheres:return "linear swept spheres support";
    case st::kCapShaderInt64:return "64-bit shader integers (shaderInt64)";
    case st::kCapFragmentStores:return "fragment shader stores (fragmentStoresAndAtomics)";
    case st::kCapHairGrooms:return "local hair groom files";
  }return "";
}
std::vector<std::string> capability_list(unsigned mask){
  std::vector<std::string> out;
  for(unsigned cap:{st::kCapRayQuery,st::kCapDlss,st::kCapFg,st::kCapMfg,st::kCapOpacityMicromap,st::kCapLinearSweptSpheres,st::kCapShaderInt64,st::kCapFragmentStores,st::kCapHairGrooms})
    if(mask&cap)out.push_back(capability_name(cap));
  return out;
}
std::string join(const std::vector<std::string>& items,const char* separator){std::string out;for(auto& x:items){if(!out.empty())out+=separator;out+=x;}return out;}
void add_unique(std::vector<std::string>& items,std::string item){if(!item.empty()&&std::find(items.begin(),items.end(),item)==items.end())items.push_back(std::move(item));}
std::string capitalised(std::string text){if(!text.empty()&&text[0]>='a'&&text[0]<='z')text[0]=char(text[0]-'a'+'A');return text;}
// Unmet requirement of one choice, or "". Startup keys are written by Save, so they never block.
std::string release_reason(const st::Knob& k,int c,unsigned caps,const std::vector<int>& values){
  if(!st::choice_supported(k,c,caps))return "Needs "+join(capability_list(k.choices[c].caps&~caps)," and ");
  for(auto& n:k.choices[c].need)if(n.knob){int j=st::knob_index(n.knob);
    if(j>=0&&values[j]>=0&&values[j]<n.min_choice)return "Needs "+std::string(st::kKnobs[j].label)+": "+st::kKnobs[j].choices[n.min_choice].label;}
  return {};
}
// Every requirement of one choice for Details, hardware included, without duplicates.
std::string release_requirements(const st::Knob& k,int c){
  std::vector<std::string> items;
  for(auto& name:capability_list(k.choices[c].caps))add_unique(items,capitalised(name));
  for(auto& n:k.choices[c].need)if(n.knob){int j=st::knob_index(n.knob);if(j>=0)add_unique(items,std::string(st::kKnobs[j].label)+": "+st::kKnobs[j].choices[n.min_choice].label);}
  for(auto& n:k.required_on)if(n.key&&c>=n.min_choice)add_unique(items,"Sets at startup: "+std::string(n.label));
  return join(items,"; ");
}
// Replaces one raw key of the user file text; render_user_ini keeps it as an unmanaged line.
std::string with_raw_key(const std::string& text,const std::string& key,const std::string& value){
  std::string out;size_t pos=0;
  while(pos<text.size()){size_t nl=text.find('\n',pos);std::string line=text.substr(pos,nl==std::string::npos?std::string::npos:nl-pos+1);pos=nl==std::string::npos?text.size():nl+1;
    std::string s=line;auto hash=s.find('#');if(hash!=std::string::npos)s.resize(hash);auto eq=s.find('=');
    if(eq!=std::string::npos&&st::trim(s.substr(0,eq))==key)continue;out+=line;}
  if(!value.empty()){if(!out.empty()&&out.back()!='\n')out+='\n';out+=key+"="+value+"\n";}
  return out;
}
std::string label(int i,int value){
  auto& k=st::kKnobs[i];if(value<0)return "Custom value";if(k.kind==st::Kind::Choice)return k.choices[value].label;
  if(k.slider.has_off&&value==0)return "Off";const std::string unit=k.slider.unit?k.slider.unit:"";
  return std::to_string(value)+(unit.empty()||unit=="%"?unit:" "+unit);
}
// What each preset sets, for the detail panel: the four values joined by a middle dot, or one value "in every preset".
std::string preset_text(int i){
  const auto& k=st::kKnobs[i];bool same=true;
  for(int p=1;p<st::kPresetCount;++p)same=same&&k.preset[p]==k.preset[0];
  if(same)return label(i,k.preset[0])+" in every preset";
  std::string out;for(int p=0;p<st::kPresetCount;++p){if(p)out+=" \xC2\xB7 ";out+=label(i,k.preset[p]);}
  return out;
}
// One change: "Name: from → to", marked when it waits for the next game start.
std::string change_line(int i,int from,int to){
  return std::string(st::kKnobs[i].label)+": "+label(i,from)+" \xE2\x86\x92 "+label(i,to)+
    (st::transition_apply(st::kKnobs[i],from,to)==st::Apply::Restart?" (after a game restart)":"");
}
// The value the On button of a slider with Off starts from: the highest preset that sets one, else the minimum
// (the rendered frame limit starts at Ultra's 58 fps, not at 30).
int on_value(const st::Knob& k){
  for(int p=st::kPresetCount-1;p>=0;--p)if(k.preset[p]>0)return k.preset[p];
  return k.slider.min;
}
// How a change reaches the running game, in the page's words. Every click is written at once (no Save).
const char* apply_text(st::Apply mode,bool release){
  if(!release)return st::apply_label(mode,false);
  switch(mode){
    case st::Apply::Live:return "Applies at once";
    case st::Apply::Hitch:return "Applies at once; may briefly pause";
    case st::Apply::Restart:return "Restart the game to apply";
    default:return "";
  }
}
}
Bridge::Bridge(State& state,Hooks hooks):state_(state),hooks_(std::move(hooks)) {adopt_state();}
void Bridge::adopt_state() {
  auto m=effective();for(size_t i=0;i<kShortcutCount;++i){auto v=st::lookup(m,bg3::hotkeys::ids[i]);if(!v.empty())state_.shortcuts[i]=state_.loaded_shortcuts[i]=v;}dev=st::same_value(st::lookup(m,"dev"),"1");
  experimental=!dev&&st::same_value(st::lookup(m,"experimental_options"),"1");
  for(int i=0;i<st::kKnobCount;++i){auto& k=st::kKnobs[i];if(!shown(k)||(k.kind==st::Kind::Choice&&!st::choice_visible(k,state_.values[i],dev,opt_in())))state_.values[i]=-1;}
}
void Bridge::settings_reloaded(){
  lowered_.changed.clear();remembered_.clear();notice_.clear();notice_also_.clear();notice_anchor_.clear();can_undo_=false;
  has_retry_=false;write_error_.clear();adopt_state();lower_for_gpu();
  status_="The settings file changed outside this window and was loaded again.";
}
st::Map Bridge::effective(const State& s) const {st::Map m;st::apply_layer(m,s.base);st::apply_layer(m,s.user);for(int i=0;i<st::kKnobCount;++i){st::KVList kv;st::knob_kvs(st::kKnobs[i],s.values[i],kv);for(auto& v:kv)m[v.first]=v.second;}return m;}
st::Map Bridge::effective() const {return effective(state_);}
bool Bridge::shown(const st::Knob& k) const {return st::knob_visible(k,dev,opt_in());}
bool Bridge::is_collection_intent(const std::string& message){Object o;return Parser{message}.parse(o)&&get<std::string>(o,"type")=="prepareReport";}
bool Bridge::is_export_intent(const std::string& message){Object o;return Parser{message}.parse(o)&&get<std::string>(o,"type")=="exportReport";}
bool Bridge::is_cancel_collection_intent(const std::string& message){Object o;if(!Parser{message}.parse(o))return false;auto type=get<std::string>(o,"type");return type=="closeReport"||type=="cancelReport";}
void Bridge::set_compatibility(GraphicsInspection p,int selected){inspection_=std::move(p);selected_=selected<0?default_adapter(inspection_):selected;compatibility_=assess_compatibility(inspection_,selected_);state_.caps=compatibility_.caps;state_.suggested=compatibility_.model_preset;state_.have_gpu=selected_>=0&&size_t(selected_)<inspection_.adapters.size();if(state_.have_gpu)state_.gpu=inspection_.adapters[selected_].gpu;lower_for_gpu();}
void Bridge::lower_for_gpu(){
  // Values this GPU cannot run are lowered now, named, and written with the next change or at Play.
  static const char* const headline="Lowered to what this GPU can run";
  if(notice_==headline){notice_.clear();notice_also_.clear();}
  lowered_.apply(state_);
  if(!lowered_.changed.empty()){notice_=headline;notice_also_.clear();notice_anchor_.clear();can_undo_=false;
    for(auto& [i,v]:lowered_.changed)notice_also_.push_back(change_line(i,v.first,v.second));}
}
// Dependencies of an edited set of values, resolved as the click is made (docs/ui_rework/PROPOSAL.md 2.3): what the
// player turned down since `before` stays down and lowers what needs it; everything else gets its prerequisites
// raised, with the startup keys they need. A need of the choice just made that cannot be met blocks the change, and
// nothing is written; anything that was already so in the file does not. With an unknown GPU needs count as supported.
bool Bridge::resolve(State& next,const std::vector<int>& before,st::KVList& keys,std::string& blocked) const {
  const unsigned caps=next.have_gpu||next.caps?next.caps:~0u;
  auto p=st::preview_dependencies(next.values,effective(next),caps,true,dev,experimental,opt_in(),&before);
  const auto refused=st::refused_choices(next.values,before,p.values,caps);
  if(!refused.empty()){blocked=join(refused,". ")+".";return false;}
  next.values=p.values;keys=p.required_keys;return true;
}
// Instant apply: `next` is written through the save hook now. On success it becomes the state, the previous state
// becomes the one Undo restores, and the notice names the change and everything that changed with it. On failure
// nothing changes (the page keeps showing what is on disk) and `retry` can be sent again.
bool Bridge::commit(State next,bool next_experimental,st::KVList keys,const std::string& headline,const std::string& anchor,bool undoable){
  Pending attempt{next,next_experimental,keys,headline,anchor,undoable};
  const Undo previous{state_.values,state_.preset,state_.shortcuts,state_.dlss5_runtime_path,experimental};
  // The release opt-in travels with the settings it unlocks; Off removes the key.
  if(!dev)next.user_text=with_raw_key(next.user_text,"experimental_options",next_experimental?"1":"");
  // Startup keys the change needs (never silently written): named with the setting that needs them.
  std::vector<std::string> key_lines;
  for(auto& kv:keys){
    std::string name="Required startup setting";
    for(int i=0;i<st::kKnobCount&&name=="Required startup setting";++i){auto& k=st::kKnobs[i];if(!shown(k))continue;
      for(auto& n:k.required_on)if(n.key&&kv.first==n.key&&next.values[i]>=n.min_choice){name=std::string(k.label)+": "+n.label;break;}
    }
    key_lines.push_back(name+": set at the next game start");
  }
  ab_selection_.append(keys);
  std::string error;
  if(hooks_.save&&!hooks_.save(next,keys,error)){
    write_error_=error.empty()?"Settings not saved. Nothing was changed.":error;retry_=std::move(attempt);has_retry_=true;notice_.clear();notice_also_.clear();status_.clear();return false;
  }
  // Every knob that moved besides the one clicked: lowered dependents (remembered for when their prerequisite comes
  // back in this session), raised prerequisites, restored dependents.
  std::vector<std::string> also;const int clicked=st::knob_index(anchor);
  for(int i=0;i<st::kKnobCount;++i){
    if(next.values[i]==previous.values[i]||i==clicked)continue;
    // A hidden opt-in option has no shown value (-1): showing it is not a change (no "Custom value -> Off").
    if(previous.values[i]<0&&st::opt_in_knob(st::kKnobs[i])&&!shown(st::kKnobs[i]))continue;
    if(shown(st::kKnobs[i])||st::opt_in_knob(st::kKnobs[i]))also.push_back(change_line(i,previous.values[i],next.values[i]));
  }
  also.insert(also.end(),key_lines.begin(),key_lines.end());
  state_=std::move(next);state_.loaded_dlss5_runtime_path=state_.dlss5_runtime_path;state_.loaded_shortcuts=state_.shortcuts;experimental=next_experimental;
  lowered_.changed.clear();ab_selection_.pending=false;write_error_.clear();has_retry_=false;status_.clear();
  notice_=headline;notice_also_=std::move(also);notice_anchor_=anchor;
  undo_=previous;can_undo_=undoable;return true;
}
std::string Bridge::handle(const std::string& message){
  Object o;if(!Parser{message}.parse(o)){status_="Launcher request failed. Reopen the launcher.";return state_json();}
  auto type=get<std::string>(o,"type");
  auto refresh_runtime=[&](){if(hooks_.dlss5RuntimeStatus)state_.dlss5_runtime_status=hooks_.dlss5RuntimeStatus(state_.dlss5_runtime_path);};
  if(type=="init"||type=="state")return state_json();
  // A message belongs to the action that produced it: the next action starts clean (opening or closing the report
  // dialog keeps it, so "Report saved" stays readable).
  if(type!="report"&&type!="closeReport"&&type!="notices")status_.clear();
  // Retry: the write that failed, exactly as it was (no dialog is opened again).
  if(type=="retry"){if(has_retry_){const Pending a=retry_;commit(a.next,a.experimental,a.keys,a.headline,a.anchor,a.undoable);}return state_json();}
  if(type=="dismiss"){notice_.clear();notice_also_.clear();can_undo_=false;write_error_.clear();has_retry_=false;return state_json();}
  if(type=="shortcut"||type=="resetShortcut"){
    auto id=get<std::string>(o,"id");int index=-1;
    for(size_t i=0;i<kShortcutCount;++i)if(id==bg3::hotkeys::ids[i])index=int(i);
    if(index<0){status_="Unknown keyboard shortcut.";return state_json();}
    auto value=type=="resetShortcut"?std::string(bg3::hotkeys::defaults[index]):get<std::string>(o,"value");
    // A change is checked against every other binding before it is written.
    auto error=bg3::hotkeys::validate_change(value,"None");
    for(size_t i=0;i<kShortcutCount&&error.empty();++i)if(int(i)!=index)error=bg3::hotkeys::validate_change(value,state_.shortcuts[i]);
    State next=state_;
    if(error.empty())next.shortcuts[index]=bg3::hotkeys::format(bg3::hotkeys::parse(value));
    if(!error.empty())status_=error;
    else if(next.shortcuts[index]!=state_.shortcuts[index])
      commit(std::move(next),experimental,{},std::string("In-game key changed: ")+state_.shortcuts[index]+" \xE2\x86\x92 "+bg3::hotkeys::format(bg3::hotkeys::parse(value)),id);
  }
  else if(type=="set"){
    int i=st::knob_index(get<std::string>(o,"id"));int value=get<int>(o,"value",INT_MIN);
    if(i<0||!shown(st::kKnobs[i])){status_="This option is unavailable. Check its requirements in Help & support.";return state_json();}
    auto& k=st::kKnobs[i];bool valid=k.kind==st::Kind::Choice?st::choice_available(k,value,dev,experimental,state_.caps,opt_in()):((k.slider.has_off&&value==0)||(value>=k.slider.min&&value<=k.slider.max&&(value-k.slider.min)%k.slider.step==0));
    if(st::choice_requires_experimental(k,value)&&!experimental)valid=false;
    if(!valid){status_="This option is unavailable. Check its requirements in Help & support.";return state_json();}
    if(value==state_.values[i])return state_json();
    State next=state_;next.values[i]=value;
    // One option turns on what it needs (all or nothing); what cannot be raised is reported by resolve().
    if(k.kind==st::Kind::Choice&&value>0)st::raise_needs(next.values,i,value,dev,experimental,state_.caps,opt_in());
    // A dependent that was lowered with its prerequisite comes back with it (this session; the file has no memory).
    auto remembered=remembered_;remembered.erase(i);
    for(auto it=remembered.begin();it!=remembered.end();){
      const auto& d=st::kKnobs[it->first];const int want=it->second;
      const bool back=next.values[it->first]>=0&&next.values[it->first]<want&&st::choice_available(d,want,dev,experimental,state_.caps,opt_in())&&st::unmet_need(d,want,next.values).empty();
      if(back){next.values[it->first]=want;it=remembered.erase(it);}else ++it;
    }
    st::KVList keys;std::string blocked;
    if(!resolve(next,state_.values,keys,blocked)){status_=std::string(k.label)+" was not changed. "+blocked;return state_json();}
    for(int j=0;j<st::kKnobCount;++j)if(j!=i&&st::kKnobs[j].kind==st::Kind::Choice&&state_.values[j]>0&&next.values[j]>=0&&next.values[j]<state_.values[j])remembered[j]=state_.values[j];
    auto selection=ab_selection_;ab_selection_.touch(k,value,opt_in());
    if(commit(std::move(next),experimental,keys,change_line(i,state_.values[i],value),k.id))remembered_=std::move(remembered);
    else ab_selection_=selection;
  }else if(type=="preset"){
    int p=get<int>(o,"value",-1);if(p<0||p>=st::kPresetCount){status_="Preset unavailable. Choose another preset.";return state_json();}
    State next=state_;next.preset=p;next.values=st::preset_values_for(p,state_.caps);
    for(int i=0;i<st::kKnobCount;++i)if(!shown(st::kKnobs[i])||std::string(st::kKnobs[i].category)=="Support")next.values[i]=state_.values[i];
    st::KVList keys;std::string blocked;
    if(!resolve(next,next.values,keys,blocked)){status_=std::string("Preset ")+st::kPresetLabel[p]+" was not applied. "+blocked;return state_json();}
    // The preset already in the file, unchanged: nothing to write and nothing to undo.
    if(p==state_.preset&&next.values==state_.values&&keys.empty())return state_json();
    if(commit(std::move(next),experimental,keys,std::string("Preset ")+st::kPresetLabel[p]+" applied",{}))remembered_.clear();
  }else if(type=="experimental"){
    bool on=get<bool>(o,"value");
    if(dev)experimental=on;
    else if(on!=experimental){
      // Release opt-in: shown options start from their stored value; hiding restores Off (qualified).
      State next=state_;
      for(int i=0;i<st::kKnobCount;++i)if(st::opt_in_knob(st::kKnobs[i])){
        if(on){if(next.values[i]<0)next.values[i]=0;}
        else next.values[i]=0;
      }
      st::KVList keys;std::string blocked;
      if(!on){
        // Hiding also turns off the unqualified choices of qualified knobs (Low-latency scene) and what needs them.
        for(int i=0;i<st::kKnobCount;++i)if(st::kKnobs[i].kind==st::Kind::Choice&&next.values[i]>0&&st::choice_requires_experimental(st::kKnobs[i],next.values[i]))next.values[i]=0;
        if(!resolve(next,state_.values,keys,blocked)){status_="Experimental options were not hidden. "+blocked;return state_json();}
      }
      if(commit(std::move(next),on,keys,on?"Experimental options shown":"Experimental options hidden and set to Off",{}))remembered_.clear();
    }
  }
  else if(type=="undo"){
    if(!can_undo_)return state_json();
    State next=state_;next.values=undo_.values;next.preset=undo_.preset;next.shortcuts=undo_.shortcuts;next.dlss5_runtime_path=undo_.dlss5_runtime_path;
    if(commit(std::move(next),undo_.experimental,{},"Undone",{},false)){remembered_.clear();notice_also_.clear();refresh_runtime();}
  }
  else if(type=="play"){
    if(!can_play_)status_="Choose the game folder or close the running game to enable Play.";
    else{
      // The file is already what the page shows. A file from an older version may still lack a prerequisite or a
      // startup key: those are written first, and named. Play never refuses a value that was already in the file.
      State next=state_;st::KVList keys;std::string blocked;
      const bool lowered=!lowered_.changed.empty();
      resolve(next,next.values,keys,blocked);
      // A fresh install has no user file: write the shown preset, else the game runs without `preset=` and the release
      // policy keeps the High/Ultra automatic paths (opacity micromaps, cutout masks) off (0.9.5 saved on every Play).
      const bool no_preset=!st::parse_ini(state_.user_text).count("preset");
      if((next.values!=state_.values||!keys.empty()||no_preset||lowered)&&!commit(std::move(next),experimental,keys,"Settings completed before Play",{}))return state_json();
      std::string error;
      if(!hooks_.play||!hooks_.play(error))status_=error.empty()?"The game could not start. See Help & support.":error;
      else{status_=error.empty()?"Game started.":error;can_play_=false;}
    }
  }else if(type=="report"){report_visible_=true;report_hint_=hooks_.reportHint?hooks_.reportHint():"";}
  else if(type=="closeReport"){report_visible_=false;}
  else if(type=="cancelReport"){status_="Report cancelled.";}
  else if(type=="browseGame"){if(hooks_.browseGame)game_path_=hooks_.browseGame();}
  else if(type=="browseDlss5Runtime"||type=="clearDlss5Runtime"){
    State next=state_;
    if(type=="clearDlss5Runtime")next.dlss5_runtime_path.clear();
    else if(hooks_.browseDlss5Runtime)next.dlss5_runtime_path=hooks_.browseDlss5Runtime();
    // A cancelled picker returns the path it was given: nothing to write.
    if(next.dlss5_runtime_path!=state_.dlss5_runtime_path){
      const bool cleared=next.dlss5_runtime_path.empty();
      commit(std::move(next),experimental,{},cleared?"DLSS 5 runtime: looking in the game folder":"DLSS 5 runtime file chosen. Restart the game to use it",{});
      refresh_runtime();
    }
  }
  else if(type=="recheck"){if(hooks_.recheck)set_compatibility(hooks_.recheck());}
  else if(type=="notices"){if(hooks_.notices)hooks_.notices();}
  else if(type=="prep"){
    // Preparation: launcher-only settings, applied at once by the host (not part of the game's settings).
    const auto action=get<std::string>(o,"action");const int value=get<int>(o,"value",0);
    if(!hooks_.prepare||!hooks_.prepare(action,value))status_="Preparation is unavailable. Reopen the launcher.";
  }
  else if(type=="adapter"){
    int selected=get<int>(o,"value",-1);if(selected>=0&&size_t(selected)<inspection_.adapters.size())set_compatibility(inspection_,selected);else status_="Choose an available GPU.";
  }
  else if(type=="prepareReport"){
    report_visible_=true;report_={};if(hooks_.prepareReport)report_=hooks_.prepareReport(get<std::string>(o,"issue"),get<bool>(o,"logs",true),get<bool>(o,"settings",true),get<bool>(o,"system",true),get<bool>(o,"save",false));else report_.message="Reports are unavailable. Reopen the launcher.";
  }else if(type=="exportReport"){
    if(report_.files.empty()||report_.status==diagnostics::Status::Cancelled||report_.status==diagnostics::Status::Failed)status_="Preview the report before saving.";
    else{std::string error;if(hooks_.exportReport&&hooks_.exportReport(report_,error))status_=error.empty()?"Report saved on your PC.":error;else status_=error.empty()?"Report not saved. Preview kept; retry or choose another folder.":error;}
  }else status_="Launcher request failed. Reopen the launcher.";
  return state_json();
}
std::string Bridge::state_json() const {
  auto preset_values=st::preset_values_for(state_.preset,state_.caps);bool custom=false;
  for(int i=0;i<st::kKnobCount;++i)if(shown(st::kKnobs[i])&&std::string(st::kKnobs[i].category)!="Support"&&state_.values[i]!=preset_values[i])custom=true;
  const int restart_total=int(restart_names_.size())+restart_others_;
  std::string out="{\"type\":\"state\",\"preset\":"+std::to_string(state_.preset)+",\"presetLabel\":"+q(st::kPresetLabel[state_.preset])+",\"recommendedPreset\":"+std::to_string(state_.suggested)+",\"restartNeeded\":"+b(restart_total>0)+",\"restartCount\":"+std::to_string(restart_total)+",\"restartBanner\":"+q(ui_state::restart_banner(restart_names_,restart_others_))+",\"restartNames\":"+strings(restart_names_)+",\"experimental\":"+b(experimental)+",\"developer\":"+b(dev)+",\"status\":"+q(status_)+",\"canPlay\":"+b(can_play_)+",\"settings\":[";
  bool first=true;for(int i=0;i<st::kKnobCount;++i){auto& k=st::kKnobs[i];if(!shown(k))continue;if(!first)out+=",";first=false;
    int value=state_.values[i];std::string maturity=k.experimental?"experimental":st::choice_maturity(k,value);
    // Opted-in release options use release copy and live on their own Experimental page.
    const bool opted=!dev&&st::opt_in_knob(k),developer=k.dev_only&&!opted;
    out+="{\"id\":"+q(k.id)+",\"title\":"+q(k.label)+",\"description\":"+q(k.desc)+",\"details\":"+q(k.details)+",\"category\":"+q(opted?"Experimental":k.category)+",\"maturity\":"+q(maturity)+",\"experimental\":"+b(k.experimental)+",\"developer\":"+b(developer)+",\"value\":"+std::to_string(value)+",\"custom\":"+b(value<0)+",\"cost\":"+q((std::string(k.cost.gpu)=="Unknown"||std::string(k.cost.gpu)=="Not measured")?"Not measured":std::string(k.cost.status)+": "+k.cost.gpu)+",\"vram\":"+q(std::string(k.cost.vram)=="Unknown"?"":k.cost.vram)+",\"provenance\":"+q(std::string(k.cost.provenance)=="No qualified measurement available."?"":k.cost.provenance)+",\"apply\":"+q(apply_text(st::transition_apply(k,value,value),!developer))+",\"applyNote\":"+q(developer?k.apply_note:"")+",\"presets\":"+q(preset_text(i))+",\"kind\":"+q(k.kind==st::Kind::Choice?"choice":"slider")+",\"choices\":[";
    bool fc=true;for(int c=0;c<st::choice_count(k);++c){if(!st::choice_visible(k,c,dev,opt_in()))continue;if(!fc)out+=",";fc=false;bool available=st::choice_available(k,c,dev,experimental,state_.caps,opt_in());
      std::string reason,requirements;
      if(developer){
        // Developer cards keep their original wording.
        auto need=st::unmet_need(k,c,state_.values);if(need.empty())need=st::unmet_key_need(k,c,effective());
        reason=!st::choice_supported(k,c,state_.caps)?"Graphics compatibility unavailable: "+capability_requirements(k.choices[c].caps & ~state_.caps,false):!available?"Enable Experimental to select":need;
        requirements=capability_requirements(k.choices[c].caps,false);
        for(auto& n:k.choices[c].need)if(n.knob){int j=st::knob_index(n.knob);if(j>=0){if(!requirements.empty())requirements+="; ";requirements+=std::string("needs ")+st::kKnobs[j].label+" "+label(j,n.min_choice);}}
        for(auto& n:k.required_on)if(n.key&&c>=n.min_choice){if(!requirements.empty())requirements+="; ";requirements+=std::string("needs ")+n.label;}
      }else{reason=release_reason(k,c,state_.caps,state_.values);requirements=release_requirements(k,c);}
      out+="{\"value\":"+std::to_string(c)+",\"label\":"+q(k.choices[c].label)+",\"apply\":"+q(apply_text(st::transition_apply(k,value,c),!developer))+",\"enabled\":"+b(available)+",\"reason\":"+q(reason)+",\"requirements\":"+q(requirements)+",\"maturity\":"+q(st::choice_maturity(k,c))+"}";}
    // What makes the shown choice do nothing, although it is stored: said on the row, never changed silently.
    std::string note;
    if(!dev&&st::waits_for_scene(k,value,effective()))note=st::kWaitsForScene;
    else if(std::string(k.id)=="frame_generation"&&value>0&&scheduling_==Scheduling::Off)note=kSchedulingOff;
    out+="],\"note\":"+q(note)+",\"min\":"+std::to_string(k.slider.min)+",\"max\":"+std::to_string(k.slider.max)+",\"step\":"+std::to_string(k.slider.step)+",\"hasOff\":"+b(k.slider.has_off)+",\"onValue\":"+std::to_string(on_value(k))+",\"unit\":"+q(k.slider.unit?k.slider.unit:"")+"}";
  }
  std::string gpu=inspection_.adapters.size()>1?"GPU not chosen":"GPU not detected",vram="Not detected",driver="Driver not detected";if(selected_>=0&&size_t(selected_)<inspection_.adapters.size()){auto& a=inspection_.adapters[selected_];gpu=a.gpu.name;driver=a.driver_version.empty()?"Driver not detected":a.driver_version;if(a.dedicated_bytes)vram=std::to_string(a.dedicated_bytes>>30)+" GiB";}
  auto fg=st::lookup(effective(),"fg");std::string fg_label=fg=="0"?"Off":fg=="2"?"2x":fg=="3"?"3x":fg=="4"?"4x":"Unknown";
  std::vector<std::string> warnings;
  if(compatibility_.hardware!=CheckState::Supported&&!compatibility_.hardware_text.empty())warnings.push_back(compatibility_.hardware_text);
  if(compatibility_.driver!=CheckState::Supported&&!compatibility_.driver_text.empty())warnings.push_back(compatibility_.driver_text);
  out+="],\"gamePath\":"+q(game_path_)+",\"compatibility\":{\"gpu\":"+q(gpu)+",\"vram\":"+q(vram)+",\"memory\":"+q(compatibility_.memory_text)+",\"driver\":"+q(driver)+",\"warnings\":"+strings(warnings)+",\"details\":"+strings({compatibility_.hardware_text,compatibility_.driver_text,compatibility_.memory_text,compatibility_.adapter_text})+",\"selected\":"+std::to_string(selected_)+",\"adapters\":[";
  for(size_t i=0;i<inspection_.adapters.size();++i){if(i)out+=",";out+="{\"value\":"+std::to_string(i)+",\"label\":"+q(inspection_.adapters[i].gpu.name)+"}";}out+="]}";
  out+=",\"presetDescriptions\":[";for(int p=0;p<st::kPresetCount;++p){if(p)out+=",";out+=q(st::kPresetDesc[p]);}out+="]";
  out+=",\"version\":"+q(version_)+",\"modStatus\":"+q(mod_status_)+",\"installProblem\":"+q(install_problem_);
  out+=",\"shortcuts\":{";for(size_t i=0;i<kShortcutCount;++i){if(i)out+=",";out+=q(bg3::hotkeys::ids[i])+":"+q(state_.shortcuts[i]);}out+="}";
  // Defaults for the Hotkeys page's "Reset" line (the bridge resets; the page only shows them).
  out+=",\"shortcutDefaults\":{";for(size_t i=0;i<kShortcutCount;++i){if(i)out+=",";out+=q(bg3::hotkeys::ids[i])+":"+q(bg3::hotkeys::defaults[i]);}out+="}";
  out+=",\"dlss5RuntimePath\":"+q(state_.dlss5_runtime_path)+",\"dlss5RuntimeStatus\":"+q(state_.dlss5_runtime_status.empty()?"Runtime status is checked when the game folder or selected file changes. NVIDIA-signed runtimes are preferred.":state_.dlss5_runtime_status);
  out+=std::string(",\"custom\":")+b(custom)+",\"frameGeneration\":"+q(fg_label)+",\"frameGenerationNote\":\"Generated frames do not increase the rendered frame rate.\"";
  if(hooks_.preparation){const auto prep=hooks_.preparation();if(!prep.empty())out+=",\"preparation\":"+prep;}
  // The last change (what, what changed with it, where, whether Undo can restore it) and a failed write (with Retry).
  out+=",\"notice\":{\"text\":"+q(notice_)+",\"also\":"+strings(notice_also_)+",\"anchor\":"+q(notice_anchor_)+",\"undo\":"+b(can_undo_&&!notice_.empty())+"}";
  out+=",\"writeError\":{\"text\":"+q(write_error_)+",\"retry\":"+b(has_retry_)+"}";
  out+=std::string(",\"report\":{\"visible\":")+b(report_visible_)+",\"privacy\":"+q(diagnostics::privacy_text)+",\"loggingHint\":"+q(report_hint_)+",\"bytes\":"+std::to_string(report_.bytes)+",\"status\":"+std::to_string(int(report_.status))+",\"message\":"+q(report_.message)+",\"files\":[";
  first=true;for(auto& f:report_.files){if(!first)out+=",";first=false;out+="{\"name\":"+q(f.name)+",\"text\":"+q(f.binary?std::string():f.text)+",\"note\":"+q(f.note)+",\"size\":"+std::to_string(f.text.size())+(f.binary?",\"binary\":true":"")+"}";}
  return out+"]}}";
}
}


