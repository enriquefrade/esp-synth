#pragma once

// Note routing logic for the two voice modes (docs/notes.md). No Arduino dependencies.
// The sketch turns these decisions into engine calls (glide, gate).

#include <stdint.h>

namespace notes {

constexpr int kVoices = 4;

// Held keys for unison mode, most recent last (last-note priority).
class NoteStack {
public:
  static constexpr int kMax = 16;

  // Adds a key, or moves it to the top if already held. When full, the oldest is dropped.
  void press(int note, int velocity);
  // Removes a key. Returns false if it was not held.
  bool release(int note);
  void clear() { size_ = 0; }

  bool empty() const { return size_ == 0; }
  int size() const { return size_; }
  int top() const { return size_ ? notes_[size_ - 1] : -1; }
  int topVelocity() const { return size_ ? vel_[size_ - 1] : 0; }

private:
  int notes_[kMax];
  int vel_[kMax];
  int size_ = 0;
};

// Voice allocation for poly mode.
class PolyAllocator {
public:
  // Picks a voice for `note`: the voice already playing it, else an idle enabled voice,
  // else the enabled voice releasing the longest, else the oldest held enabled voice
  // (stolen). Returns -1 when no voice is enabled.
  // enabled[v]: oscillator is on. idle[v]: its envelope is silent.
  int noteOn(int note, const bool enabled[kVoices], const bool idle[kVoices]);
  // Returns the voice that was playing `note`, or -1.
  int noteOff(int note);
  void clear();

  int noteOf(int v) const { return note_[v]; }

private:
  int note_[kVoices] = {-1, -1, -1, -1};  // held note per voice, -1 = not held
  uint32_t onSeq_[kVoices] = {};
  uint32_t offSeq_[kVoices] = {};
  uint32_t seq_ = 0;
};

}  // namespace notes
