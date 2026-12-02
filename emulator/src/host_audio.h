#pragma once

#include <stdint.h>

#include <vector>

// Virtual mode: every sample rendered so far (mono, 24 kHz).
const std::vector<int16_t> &hostAudioRecorded();
