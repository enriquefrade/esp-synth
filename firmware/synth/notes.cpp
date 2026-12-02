#include "notes.h"

namespace notes {

void NoteStack::press(int note, int velocity) {
  release(note);  // re-pressing a held key moves it to the top
  if (size_ == kMax) {
    for (int i = 1; i < size_; i++) {
      notes_[i - 1] = notes_[i];
      vel_[i - 1] = vel_[i];
    }
    size_--;
  }
  notes_[size_] = note;
  vel_[size_] = velocity;
  size_++;
}

bool NoteStack::release(int note) {
  for (int i = 0; i < size_; i++) {
    if (notes_[i] != note) continue;
    for (int j = i + 1; j < size_; j++) {
      notes_[j - 1] = notes_[j];
      vel_[j - 1] = vel_[j];
    }
    size_--;
    return true;
  }
  return false;
}

int PolyAllocator::noteOn(int note, const bool enabled[kVoices], const bool idle[kVoices]) {
  int pick = -1;

  // 1. The voice already holding this note.
  for (int v = 0; v < kVoices && pick < 0; v++) {
    if (enabled[v] && note_[v] == note) pick = v;
  }
  // 2. An idle voice not holding a note (released the longest ago first, for rotation).
  if (pick < 0) {
    for (int v = 0; v < kVoices; v++) {
      if (!enabled[v] || note_[v] >= 0 || !idle[v]) continue;
      if (pick < 0 || offSeq_[v] < offSeq_[pick]) pick = v;
    }
  }
  // 3. A releasing voice: the one released the longest ago.
  if (pick < 0) {
    for (int v = 0; v < kVoices; v++) {
      if (!enabled[v] || note_[v] >= 0) continue;
      if (pick < 0 || offSeq_[v] < offSeq_[pick]) pick = v;
    }
  }
  // 4. Steal the oldest held voice.
  if (pick < 0) {
    for (int v = 0; v < kVoices; v++) {
      if (!enabled[v]) continue;
      if (pick < 0 || onSeq_[v] < onSeq_[pick]) pick = v;
    }
  }
  if (pick < 0) return -1;

  note_[pick] = note;
  onSeq_[pick] = ++seq_;
  return pick;
}

int PolyAllocator::noteOff(int note) {
  for (int v = 0; v < kVoices; v++) {
    if (note_[v] != note) continue;
    note_[v] = -1;
    offSeq_[v] = ++seq_;
    return v;
  }
  return -1;
}

void PolyAllocator::clear() {
  for (int v = 0; v < kVoices; v++) note_[v] = -1;
}

}  // namespace notes
