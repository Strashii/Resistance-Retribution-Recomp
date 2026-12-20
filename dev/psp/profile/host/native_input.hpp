#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace pspweb::native {
struct Movement { std::uint8_t x, y; };
inline Movement keyboard_movement(bool left,bool right,bool up,bool down) {
    float x=static_cast<float>(static_cast<int>(right)-static_cast<int>(left));
    float y=static_cast<float>(static_cast<int>(down)-static_cast<int>(up));
    const float length=std::hypot(x,y);if(length>1.0f){x/=length;y/=length;}
    return {static_cast<std::uint8_t>(std::clamp(128+static_cast<int>(std::lround(x*127)),0,255)),
            static_cast<std::uint8_t>(std::clamp(128+static_cast<int>(std::lround(y*127)),0,255))};
}
inline bool keyboard_selected(int mode,bool last_keyboard){return mode==1 || (mode==0 && last_keyboard);}
inline bool should_capture(bool focused,bool settings_open,bool allowed,bool keyboard){return focused && !settings_open && allowed && keyboard;}
struct MouseButtons {
    bool left{},right{},middle{},ignore_until_release{};
    void press(unsigned button,bool capture_click=false){
        if(capture_click){ignore_until_release=true;return;}
        if(ignore_until_release)return;
        if(button==1)left=true;else if(button==3)right=true;else if(button==2)middle=true;
    }
    void release(unsigned button){
        if(button==1)left=false;else if(button==3)right=false;else if(button==2)middle=false;
        if(!left&&!right&&!middle)ignore_until_release=false;
    }
    void clear(){left=right=middle=false;ignore_until_release=false;}
    std::uint32_t bits() const {return (left?0x0200u:0u)|(right?0x0100u:0u)|(middle?0x2000u:0u);}
};
struct MousePulse {
    float x{},y{};
    void clear(){x=y=0;}
    void add(int dx,int dy,int sensitivity,bool invert_x,bool invert_y,int vertical_sensitivity=100){
        const float gain=static_cast<float>(sensitivity)/350.0f;
        x=std::clamp(x+(invert_x?-dx:dx)*gain,-0.5f,0.5f);
        y=std::clamp(y+(invert_y?-dy:dy)*gain*vertical_sensitivity/100.0f,-0.5f,0.5f);
    }
    std::uint32_t sample(){std::uint32_t bits=0;
        if(std::abs(x)>=0.5f){const bool right=x>0;x+=right?-0.5f:0.5f;bits|=right?0x2000u:0x8000u;}
        if(std::abs(y)>=0.5f){const bool down=y>0;y+=down?-0.5f:0.5f;bits|=down?0x4000u:0x1000u;}
        return bits;
    }
};
inline bool input_selftest(){
    auto m=keyboard_movement(false,true,true,false);if(m.x<=128||m.y>=128)return false;
    const float diagonal=std::hypot((m.x-128)/127.0f,(m.y-128)/127.0f);if(diagonal>1.02f)return false;
    if(!keyboard_selected(1,false)||keyboard_selected(2,true)||!keyboard_selected(0,true)||should_capture(false,false,true,true)||should_capture(true,true,true,true)||!should_capture(true,false,true,true))return false;
    MouseButtons b;b.press(1,true);if(b.bits()!=0)return false;b.release(1);b.press(1);if(b.bits()!=0x200u)return false;
    b.press(3);if(b.bits()!=0x300u)return false;b.release(1);if(b.bits()!=0x100u)return false;
    b.release(3);if(b.bits()!=0)return false;
    b.press(1);b.press(3);if(b.bits()!=0x300u)return false;
    const auto moving=keyboard_movement(false,true,true,false);if(moving.x<=128||moving.y>=128)return false;
    b.clear();if(b.bits()!=0)return false;
    MousePulse small;small.add(1,0,100,false,false);if(small.sample()!=0)return false;
    small.add(1,0,100,false,false);if((small.sample()&0x2000u)==0)return false;
    MousePulse vertical;vertical.add(0,2,100,false,false,25);if(vertical.sample()!=0)return false;
    vertical.add(0,2,100,false,false,200);if((vertical.sample()&0x4000u)==0)return false;
    MousePulse p;p.add(5,-5,100,false,false);if((p.sample()&0xA000u)!=0x2000u)return false;
    p.clear();if(p.sample()!=0)return false;p.add(5,0,100,true,false);
    if((p.sample()&0x8000u)==0)return false;
    b.press(1);p.add(5,0,100,false,false);const auto combined=b.bits()|p.sample();
    if((combined&0x2200u)!=0x2200u)return false;
    b.clear();p.clear();return b.bits()==0&&p.sample()==0;
}
}
