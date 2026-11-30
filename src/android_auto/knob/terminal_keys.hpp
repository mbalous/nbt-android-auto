#ifndef NBT_TERMINAL_KEYS_HPP
#define NBT_TERMINAL_KEYS_HPP

class TerminalKeys {
public:
    enum { PASS = 0, CONSUME = 1, SHORT_BACK = 2, LEAVE_BACK = 4,
           LEAVE_MENU = 8, SHOW = 16, CANCEL = 32 };
    TerminalKeys() : back_(false), backVisible_(false), long_(false), menu_(false), downAt_(0) {}

    int back(bool down, bool cancel, bool visible, bool running, long long now) {
        if (down) {
            if (cancel || !running || back_) return CONSUME;
            back_=true; backVisible_=visible; long_=false; downAt_=now;
            return CONSUME;
        }
        if (!back_) return CONSUME;
        back_=false;
        if (cancel || !running) return CONSUME | CANCEL;
        if (long_) return CONSUME;
        if (visible != backVisible_) return CONSUME;
        if (now-downAt_ >= 700) return CONSUME | (visible ? LEAVE_BACK : SHOW);
        return CONSUME | (visible ? SHORT_BACK : 0);
    }

    int menu(bool down, bool cancel, bool visible, bool running) {
        if (!down) {
            if (!menu_) return PASS;
            menu_=false;
            return CONSUME | (cancel ? CANCEL : 0);
        }
        if (cancel || !visible || !running) return PASS;
        if (menu_) return CONSUME;
        menu_=true;
        return CONSUME | LEAVE_MENU;
    }

    int tick(bool visible, bool running, long long now) {
        if (!running) return reset();
        if (back_ && !long_ && visible != backVisible_) {
            back_=false;
            return 0;
        }
        if (back_ && !long_ && now-downAt_ >= 700) {
            long_=true;
            return backVisible_ ? LEAVE_BACK : SHOW;
        }
        return 0;
    }
    int reset() {
        const bool wasHeld=back_||menu_;
        back_=false; menu_=false; long_=false;
        return wasHeld?CANCEL:0;
    }
    bool backHeld() const { return back_; }
    bool menuHeld() const { return menu_; }
private:
    bool back_, backVisible_, long_, menu_;
    long long downAt_;
};

#endif
