// Optional BrowserAudio route: NBT-AAD mixes PCM into the original NBT's A2I input_stereo_3.
// The aa-audio switch selects it; the default is the f6 mixer in aa_media_out.hpp.
// audioconn builds/removes the interrupting ConnectionMaster connection (normally 0xb8).
#ifndef NBT_AA_AUDIO_HPP
#define NBT_AA_AUDIO_HPP

namespace nbt {
class AASession;
}

namespace aa_audio {

// Before session.start(): when browser mode is on, creates the backend and registers the session's audio callbacks.
// Returns true when audio is active for this session.
bool setup(nbt::AASession& session);
// After session.stop() (the session thread has ended): ends the session for the backend and shuts it down.
void shutdown();
// The car's master volume in percent (0..100, from nbt_knob): sets the Android Auto media gain. The browser connection
// is not attenuated by the car, so without this the steering-wheel / knob volume did nothing for Android Auto sound.
// Any thread; ignored when audio is off. NBT_AA_VOLUME=0 (file aa-volume-off) keeps the gain fixed at 0 dB.
void setVolume(int percent);
} // namespace aa_audio

#endif
