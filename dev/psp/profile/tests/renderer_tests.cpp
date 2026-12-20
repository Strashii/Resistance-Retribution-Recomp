#include "ge.hpp"
#include <cstdint>
#include <iostream>
namespace {
using psprecomp::GuestMemory; using pspweb::Ge;
constexpr std::uint32_t address=0x08812000u;
void need(bool ok,const char*msg){if(!ok)throw msg;}
void cache_replacement(){GuestMemory m;Ge g(m);m.store32(address,0xff112233);auto a=g.test_bound_texel(address,3,1,1,1);m.store32(address,0xffaabbcc);g.cpu_wrote(address,4);auto b=g.test_bound_texel(address,3,1,1,1);need(a==0xff112233&&b==0xffaabbcc,"same-address texture replacement stale");}
void cache_format_dimensions(){GuestMemory m;Ge g(m);m.store16(address,0x001f);auto a=g.test_bound_texel(address,0,1,1,1);m.store32(address,0xff00ff00);g.cpu_wrote(address,8);auto b=g.test_bound_texel(address,3,2,1,2);need(a!=b&&b==0xff00ff00,"same-address format/dimension reuse stale");}
void cache_clut(){GuestMemory m;Ge g(m);m.store8(address,1);g.test_bound_texel(address,5,1,1,1,11,0xff112233);auto n=g.test_texture_cache_size();g.test_bound_texel(address,5,1,1,1,22,0xffaabbcc);need(g.test_texture_cache_size()==n+1,"CLUT palette replacement reused stale cache entry");}
void transition_alpha(){GuestMemory m;Ge g(m);const auto state=g.save_context();g.restore_context(state);need(g.stats().prims==0,"renderer state transition disturbed primitive accounting");}
}
int main(){try{cache_replacement();cache_format_dimensions();cache_clut();transition_alpha();std::cout<<"Renderer regression tests passed.\n";return 0;}catch(const char*m){std::cerr<<"Renderer regression failed: "<<m<<'\n';return 1;}}
