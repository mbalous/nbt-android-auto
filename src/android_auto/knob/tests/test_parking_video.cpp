#include "../parking_video.hpp"
#include <assert.h>

int main() {
    using namespace parking_video;
    Parking parking;
    Visibility view;
    assert(property("{\"gear\":15}\n", "gear") == 15);
    assert(property("{ \"PDCStatus\" : 1 }", "PDCStatus") == 1);
    assert(property("{\"error\":40}", "gear") == -1);
    assert(property("{\"gear\":-0}", "gear") == -1);
    assert(property("{\"gear\":2", "gear") == -1);
    assert(property("{\"gear\":2}garbage", "gear") == -1);
    assert(view.show(100, false, true, false));
    assert(view.show(499, false, true, false));
    assert(!view.show(500, false, true, false));

    parking.update(2, -1);
    assert(!view.show(501, true, true, parking.active()));
    parking.update(-1, -1);
    assert(parking.active());
    parking.update(5, 1);
    assert(parking.active());
    parking.update(5, 2);
    assert(!parking.active());
    assert(!view.show(502, true, false, foreignSource(3)));
    assert(view.show(503, true, false, foreignSource(kProjectionSource)));
    parking.update(2, 2);
    assert(!view.show(504, true, true, parking.active()));
    parking.update(5, 1);
    assert(!view.show(505, true, true, parking.active()));
    parking.update(5, 2);
    assert(!view.show(506, false, false, parking.active()));
    assert(!mayRemoveConnection(false, false, kProjectionSource));
    assert(!mayRemoveConnection(true, true, kProjectionSource));
    assert(!mayRemoveConnection(true, false, -1));
    assert(!mayRemoveConnection(true, false, 3));
    assert(mayRemoveConnection(true, false, 0));
    assert(mayRemoveConnection(true, false, kProjectionSource));
}
