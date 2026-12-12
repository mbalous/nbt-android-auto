#ifndef NBT_BMW_HMI_HPP
#define NBT_BMW_HMI_HPP

#include <stdint.h>

namespace bmw {
class IDispatcher;
class Bundle;
class IPluginApp;
class Parcel {
public:
    bool readBool(bool&) const;
};
class TextID {
public:
    explicit TextID(unsigned id);
private:
    uint32_t storage_[4];  // existing original-NBT caller uses only the first eight bytes
};
template<class T> class BasicString {
public:
    BasicString(const T*);
    BasicString(const BasicString&);
    ~BasicString();
private:
    T* data_;  // original-NBT one-pointer layout; construction still belongs to the framework
};
class Runnable {
public:
    virtual ~Runnable() {}
    virtual void run() = 0;
};
template<class R, class A1, class A2, class A3, class A4> struct Delegate {
    void* object;
    R (*stub)(void*, A1);
};
typedef Delegate<bool, const Parcel&, void, void, void> ActionDelegate;
typedef Delegate<bool, const BasicString<unsigned short>&, void, void, void> CdsDelegate;

class PluginApp {
public:
    PluginApp(IDispatcher&, BasicString<char>, const Bundle&, const Bundle&);
    ~PluginApp();
    void post(Runnable*, unsigned);
    void triggerEvent(unsigned);
    void updateModel(unsigned, const TextID&);
    void updateModel(unsigned, bool);
    void updateModel(unsigned, int);
    void addHandler(unsigned, const ActionDelegate&);
    void addHandler(unsigned, unsigned, const ActionDelegate&);
    void cdsAddPropertyChangedEventHandler(BasicString<char>&, unsigned, const CdsDelegate&);
    void cdsRemovePropertyChangedEventHandler(BasicString<char>&);
    void stop();
private:
    uint32_t opaque_[1024];  // caller-allocated size used by this repository; not a recovered complete definition
};
}

#endif
