#include "../ref/most/client.cpp"

#include <stdio.h>
#include <stdlib.h>

namespace {
nbt::DsiClient* client;
unsigned requests;
struct Frame { uint32_t id; const uint8_t* data; uint32_t size; };

void require(bool condition, const char* message) {
    if (!condition) {
        fprintf(stderr, "MOST send state: %s\n", message);
        exit(1);
    }
}

void notify(uint32_t id, const std::vector<uint8_t>& data) {
    Frame frame = {id, &data[0], static_cast<uint32_t>(data.size())};
    nbt::DsiClient::onDataTramp(client, &frame);
}
void registration(uint32_t id) {
    std::vector<uint8_t> data;
    nbt::most::putLe32(data, id);
    nbt::most::putLe16(data, 0x1234);
    notify(nbt::most::kInfoClientResponse, data);
}
void comm(uint32_t value) {
    std::vector<uint8_t> data;
    nbt::most::putLe32(data, value);
    notify(nbt::most::kAttrCommState, data);
}
void tap(const nbt::most::View&, nbt::most::MsgClass, void*) {}
}

namespace nbt {
DsiClient::DsiClient()
    : lib_(NULL), conn_(NULL), cli_(NULL), attached_(false), quiet_(false),
      attachedCb_(NULL), dataCb_(NULL), detachedCb_(NULL), user_(NULL) {}
void DsiClient::setCallbacks(AttachedCb a, DataCb d, void* user) {
    attachedCb_ = a; dataCb_ = d; user_ = user;
}
bool DsiClient::open(const char*, const char*, int, int) { client = this; return true; }
void DsiClient::putU32(std::vector<uint8_t>& v, uint32_t x) {
    while (v.size() % 4) v.push_back(0);
    most::putLe32(v, x);
}
void DsiClient::putString(std::vector<uint8_t>& v, const char* s) {
    size_t n = strlen(s) + 1;
    putU32(v, static_cast<uint32_t>(n));
    v.insert(v.end(), s, s + n);
    while (v.size() % 4) v.push_back(0);
}
bool DsiClient::setNotification(uint32_t) { return attached_; }
bool DsiClient::sendRequest(uint32_t, const std::vector<uint8_t>&) {
    if (!attached_) return false;
    ++requests;
    return true;
}
void DsiClient::onAttachedTramp(void* self) {
    DsiClient* c = static_cast<DsiClient*>(self);
    c->attached_ = true;
    if (c->attachedCb_) c->attachedCb_(c, c->user_);
}
void DsiClient::onDetachedTramp(void* self) {
    DsiClient* c = static_cast<DsiClient*>(self);
    c->attached_ = false;
    if (c->detachedCb_) c->detachedCb_(c, c->user_);
}
void DsiClient::onDataTramp(void* self, void* input) {
    DsiClient* c = static_cast<DsiClient*>(self);
    Frame* frame = static_cast<Frame*>(input);
    if (c->dataCb_) c->dataCb_(c, 0, frame->id, 0, frame->data, frame->size, c->user_);
}
}

int main() {
    nbt::most::Client most;
    nbt::most::Msg msg = nbt::most::Msg();
    require(most.setTap(&tap, NULL) && most.start("test"), "start");
    require(!most.send(msg), "detached send rejected");
    nbt::DsiClient::onAttachedTramp(client);
    require(!most.send(msg), "unregistered send rejected");
    registration(42);
    require(most.send(msg), "send before first communication status");
    comm(nbt::most::kCommStateOk);
    require(most.send(msg), "send when communication is up");
    comm(0);
    unsigned before = requests;
    require(most.state() == nbt::most::kCommNotOk && !most.send(msg) && requests == before,
            "communication loss rejects send without request");
    comm(nbt::most::kCommStateOk);
    require(most.send(msg), "send resumes when communication returns");
    nbt::DsiClient::onDetachedTramp(client);
    require(!most.send(msg), "detach rejects send");
    nbt::DsiClient::onAttachedTramp(client);
    registration(nbt::most::kClientRefused);
    require(!most.send(msg), "refused registration rejects send");
    puts("MOST_SEND_STATE_OK");
    return 0;
}
