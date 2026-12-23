// common/sl_init_trigger.h: when slSetVulkanInfo runs. No Vulkan.
#include "../common/sl_init_trigger.h"
#include <cstdio>
#include <cstdlib>
using namespace bg3::sl_init;
static unsigned checks;
#define CHECK(x) do{++checks;if(!(x)){std::printf("FAIL %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
int main(){
 // Key off: the old behaviour (first vkGetDeviceQueue when early, else the swapchain).
 CHECK(init_now(0,false,Trigger::DeviceQueue));
 CHECK(!init_now(0,false,Trigger::GameNgxInit));
 CHECK(init_now(0,false,Trigger::Swapchain));
 CHECK(!init_now(1,false,Trigger::DeviceQueue));
 CHECK(!init_now(1,false,Trigger::GameNgxInit));
 CHECK(init_now(1,false,Trigger::Swapchain));
 // Key on: a vkGetDeviceQueue (maybe from a layer above, inside its vkCreateDevice) never
 // starts it; the game's NGX Init does, and the swapchain stays the fallback.
 CHECK(!init_now(0,true,Trigger::DeviceQueue));
 CHECK(init_now(0,true,Trigger::GameNgxInit));
 CHECK(init_now(0,true,Trigger::Swapchain));
 // At the swapchain (sl_init_at=1) the key changes nothing.
 CHECK(!init_now(1,true,Trigger::DeviceQueue));
 CHECK(!init_now(1,true,Trigger::GameNgxInit));
 CHECK(init_now(1,true,Trigger::Swapchain));
 // NGX: Streamline owns it only where its DLSS-G plugin really initialised it.
 CHECK(ngx_owner(true,DlssgSupport::Ok,true)==NgxOwner::Streamline);
 CHECK(ngx_owner(true,DlssgSupport::HwsDisabled,true)==NgxOwner::Streamline);
 CHECK(ngx_owner(true,DlssgSupport::HwsDisabled,false)==NgxOwner::Game);   // old driver hidden behind HWS off
 CHECK(ngx_owner(true,DlssgSupport::No,true)==NgxOwner::Game);             // RTX 20/30: loaded, unsupported
 CHECK(ngx_owner(true,DlssgSupport::No,false)==NgxOwner::Game);
 CHECK(ngx_owner(false,DlssgSupport::Ok,true)==NgxOwner::Game);
 CHECK(!forward_game_init(NgxOwner::Streamline,true));
 CHECK(forward_game_init(NgxOwner::Game,true));
 CHECK(!forward_game_init(NgxOwner::Undecided,true));    // sl_init_at=1: Streamline follows at the swapchain
 CHECK(forward_game_init(NgxOwner::Undecided,false));    // a device Streamline never took
 // Loading: with reflex_without_fg=0 only FG (or the dev key sl) loads Streamline, as before.
 for(int reflex=0;reflex<3;++reflex){
  CHECK(load_plan(0,false,false,reflex)==Load::None);
  CHECK(load_plan(2,false,false,reflex)==Load::Full);
  CHECK(load_plan(4,false,true,reflex)==Load::Full);
  CHECK(load_plan(0,true,false,reflex)==Load::Full);
 }
 CHECK(load_plan(0,false,true,0)==Load::None);
 CHECK(load_plan(0,false,true,1)==Load::ReflexOnly);
 CHECK(load_plan(0,false,true,2)==Load::ReflexOnly);
 std::printf("sl_init_trigger_test: %u checks passed\n",checks);
 return 0;
}
