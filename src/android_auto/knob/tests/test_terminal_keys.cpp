#include "../terminal_keys.hpp"
#include <assert.h>

int main() {
    TerminalKeys keys;
    assert(keys.back(true,false,true,true,1000)==TerminalKeys::CONSUME);
    assert(keys.tick(true,true,1699)==0);
    assert(keys.back(false,false,true,true,1699)==(TerminalKeys::CONSUME|TerminalKeys::SHORT_BACK));
    assert(keys.back(true,false,true,true,2000)==TerminalKeys::CONSUME);
    assert(keys.tick(true,true,2700)==TerminalKeys::LEAVE_BACK);
    assert(keys.backHeld());
    assert(keys.tick(false,true,2750)==0 && keys.backHeld());
    assert(keys.back(false,false,false,true,2800)==TerminalKeys::CONSUME && !keys.backHeld());
    assert(keys.back(true,false,false,true,3000)==TerminalKeys::CONSUME);
    assert(keys.tick(false,true,3700)==TerminalKeys::SHOW);
    assert(keys.back(false,false,true,true,3800)==TerminalKeys::CONSUME);
    assert(keys.back(true,false,true,true,4000)==TerminalKeys::CONSUME);
    assert(keys.back(false,true,true,true,4200)==(TerminalKeys::CONSUME|TerminalKeys::CANCEL));
    assert(keys.back(true,false,true,true,5000)==TerminalKeys::CONSUME);
    assert(keys.back(false,false,true,true,5700)==(TerminalKeys::CONSUME|TerminalKeys::LEAVE_BACK));
    assert(keys.menu(true,false,true,true)==(TerminalKeys::CONSUME|TerminalKeys::LEAVE_MENU));
    assert(keys.menuHeld());
    assert(keys.menu(false,false,false,true)==TerminalKeys::CONSUME && !keys.menuHeld());
    assert(keys.menu(true,false,true,true)==(TerminalKeys::CONSUME|TerminalKeys::LEAVE_MENU));
    assert(keys.menu(false,true,false,true)==(TerminalKeys::CONSUME|TerminalKeys::CANCEL));
    assert(keys.back(true,false,true,false,6000)==TerminalKeys::CONSUME);
    assert(keys.tick(true,false,7000)==0);
    assert(keys.back(true,false,true,true,8000)==TerminalKeys::CONSUME);
    assert(keys.tick(true,false,8100)==TerminalKeys::CANCEL);
    assert(keys.tick(true,false,8200)==0);
    assert(keys.menu(true,false,true,true)==(TerminalKeys::CONSUME|TerminalKeys::LEAVE_MENU));
    assert(keys.reset()==TerminalKeys::CANCEL && !keys.menuHeld());
    assert(keys.reset()==0);
    assert(keys.back(true,false,true,true,9000)==TerminalKeys::CONSUME);
    assert(keys.reset()==TerminalKeys::CANCEL && !keys.backHeld());
    assert(keys.tick(true,true,9800)==0);
}
