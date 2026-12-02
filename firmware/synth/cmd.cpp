#include "cmd.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "env_params.h"
#include "fx_params.h"

namespace cmd {

namespace {

// Splits `line` into up to 5 lowercase tokens. Returns the token count.
int tokenize(const char* line, char tokens[][24], int maxTokens) {
  int count = 0;
  const char* p = line;
  while (*p && count < maxTokens) {
    while (*p && isspace((unsigned char)*p)) p++;
    if (!*p) break;
    int n = 0;
    while (*p && !isspace((unsigned char)*p) && n < 23) {
      tokens[count][n++] = (char)tolower((unsigned char)*p);
      p++;
    }
    tokens[count][n] = '\0';
    while (*p && !isspace((unsigned char)*p)) p++;  // skip overlong tails
    count++;
  }
  return count;
}

bool parseNumber(const char* s, float *out) {
  char *end = nullptr;
  float v = strtof(s, &end);
  if (end == s || *end != '\0') return false;
  *out = v;
  return true;
}

bool parseVoice(const char* s, int *out) {
  float v;
  if (!parseNumber(s, &v)) return false;
  int n = (int)v;
  if ((float)n != v || n < 1 || n > 4) return false;
  *out = n - 1;
  return true;
}

Command fail(const char** error, const char* reason) {
  if (error) *error = reason;
  Command c;
  c.type = Type::Invalid;
  return c;
}

// Dynamic error texts are formatted into this buffer. The parser is single-threaded,
// and the returned pointer is only valid until the next parse() call that fails.
char errBuf[128];

const char* fxUnknownEffect() {
  int len = snprintf(errBuf, sizeof(errBuf), "unknown effect (");
  for (int i = 0; i < fxp::kNumEffects && len < (int)sizeof(errBuf); i++) {
    len += snprintf(errBuf + len, sizeof(errBuf) - len, "%s%s", i ? ", " : "", fxp::kEffects[i].name);
  }
  if (len < (int)sizeof(errBuf)) snprintf(errBuf + len, sizeof(errBuf) - len, ")");
  return errBuf;
}

const char* fxUnknownParam(const fxp::EffectDef& eff) {
  int len = snprintf(errBuf, sizeof(errBuf), "unknown parameter for %s (", eff.name);
  for (int i = 0; i < eff.numParams && len < (int)sizeof(errBuf); i++) {
    len += snprintf(errBuf + len, sizeof(errBuf) - len, "%s%s", i ? ", " : "", eff.params[i].name);
  }
  if (len < (int)sizeof(errBuf)) snprintf(errBuf + len, sizeof(errBuf) - len, ")");
  return errBuf;
}

int findEffect(const char* s) {
  for (int i = 0; i < fxp::kNumEffects; i++) {
    if (!strcmp(fxp::kEffects[i].name, s)) return i;
  }
  return -1;
}

int findParam(const fxp::EffectDef& eff, const char* s) {
  for (int i = 0; i < eff.numParams; i++) {
    if (!strcmp(eff.params[i].name, s)) return i;
  }
  return -1;
}

// fx [<effect> on|off | <effect> <param> <value> | off]
Command parseFx(char tokens[][24], int n, const char** error) {
  static const char kUsage[] = "usage: fx [<effect> on|off | <effect> <param> <value> | off]";
  Command c;
  c.type = Type::FxStatus;
  if (n == 1) return c;
  if (n > 4) return fail(error, kUsage);

  if (n == 2 && !strcmp(tokens[1], "off")) {
    c.type = Type::FxEnable;  // fx = -1: all effects
    c.flag = false;
    return c;
  }

  int e = findEffect(tokens[1]);
  if (n == 2) {
    // "fx on" is a usage error, not an unknown effect.
    if (e < 0 && strcmp(tokens[1], "on")) return fail(error, fxUnknownEffect());
    return fail(error, kUsage);
  }
  if (e < 0) return fail(error, fxUnknownEffect());
  const fxp::EffectDef& eff = fxp::kEffects[e];

  if (n == 3) {
    if (strcmp(tokens[2], "on") && strcmp(tokens[2], "off")) return fail(error, kUsage);
    c.type = Type::FxEnable;
    c.fx = e;
    c.flag = !strcmp(tokens[2], "on");
    return c;
  }

  // n == 4: fx <effect> <param> <value>
  int p = findParam(eff, tokens[2]);
  if (p < 0) return fail(error, fxUnknownParam(eff));
  const fxp::ParamDef& pd = eff.params[p];

  float v;
  if (!parseNumber(tokens[3], &v)) return fail(error, "value must be a number");
  // Written as a negated comparison so NaN (accepted by strtof) is rejected too.
  if (!(v >= pd.min && v <= pd.max)) {
    snprintf(errBuf, sizeof(errBuf), "%s %s must be %g-%g", eff.name, pd.name,
             (double)pd.min, (double)pd.max);
    return fail(error, errBuf);
  }
  if (pd.integer && v != (float)(int)v) {
    snprintf(errBuf, sizeof(errBuf), "%s %s must be a whole number", eff.name, pd.name);
    return fail(error, errBuf);
  }

  c.type = Type::FxParam;
  c.fx = e;
  c.fxParam = p;
  c.value = v;
  return c;
}

// Whole number in [lo, hi]. The range test comes first, so NaN and infinities
// (accepted by strtof) never reach the int cast.
bool parseIntInRange(const char* s, int lo, int hi, int* out) {
  float v;
  if (!parseNumber(s, &v)) return false;
  if (!(v >= (float)lo && v <= (float)hi)) return false;
  int n = (int)v;
  if ((float)n != v) return false;
  *out = n;
  return true;
}

const char* envUnknownParam() {
  int len = snprintf(errBuf, sizeof(errBuf), "unknown envelope parameter (");
  for (int i = 0; i < envp::kNumParams && len < (int)sizeof(errBuf); i++) {
    len += snprintf(errBuf + len, sizeof(errBuf) - len, "%s%s", i ? ", " : "", envp::kEnvParams[i].name);
  }
  if (len < (int)sizeof(errBuf)) snprintf(errBuf + len, sizeof(errBuf) - len, ")");
  return errBuf;
}

// noteon <note> [velocity]
Command parseNoteOn(char tokens[][24], int n, const char** error) {
  if (n < 2 || n > 3) {
    snprintf(errBuf, sizeof(errBuf), "usage: noteon <note %d-%d> [velocity %d-%d]",
             envp::kNoteMin, envp::kNoteMax, envp::kVelocityMin, envp::kVelocityMax);
    return fail(error, errBuf);
  }
  Command c;
  c.type = Type::NoteOn;
  if (!parseIntInRange(tokens[1], envp::kNoteMin, envp::kNoteMax, &c.note)) {
    snprintf(errBuf, sizeof(errBuf), "note must be %d-%d", envp::kNoteMin, envp::kNoteMax);
    return fail(error, errBuf);
  }
  c.velocity = envp::kVelocityDefault;
  if (n == 3 && !parseIntInRange(tokens[2], envp::kVelocityMin, envp::kVelocityMax, &c.velocity)) {
    snprintf(errBuf, sizeof(errBuf), "velocity must be %d-%d", envp::kVelocityMin, envp::kVelocityMax);
    return fail(error, errBuf);
  }
  return c;
}

// noteoff <note>
Command parseNoteOff(char tokens[][24], int n, const char** error) {
  if (n != 2) {
    snprintf(errBuf, sizeof(errBuf), "usage: noteoff <note %d-%d>", envp::kNoteMin, envp::kNoteMax);
    return fail(error, errBuf);
  }
  Command c;
  c.type = Type::NoteOff;
  if (!parseIntInRange(tokens[1], envp::kNoteMin, envp::kNoteMax, &c.note)) {
    snprintf(errBuf, sizeof(errBuf), "note must be %d-%d", envp::kNoteMin, envp::kNoteMax);
    return fail(error, errBuf);
  }
  return c;
}

// env [<param> <value>]
Command parseEnv(char tokens[][24], int n, const char** error) {
  Command c;
  c.type = Type::EnvStatus;
  if (n == 1) return c;
  if (n != 3) return fail(error, "usage: env [<param> <value>]");

  int p = -1;
  for (int i = 0; i < envp::kNumParams; i++) {
    if (!strcmp(envp::kEnvParams[i].name, tokens[1])) p = i;
  }
  if (p < 0) return fail(error, envUnknownParam());
  const fxp::ParamDef& pd = envp::kEnvParams[p];

  float v;
  if (!parseNumber(tokens[2], &v)) return fail(error, "value must be a number");
  // Negated comparison so NaN is rejected too.
  if (!(v >= pd.min && v <= pd.max)) {
    snprintf(errBuf, sizeof(errBuf), "env %s must be %g-%g", pd.name,
             (double)pd.min, (double)pd.max);
    return fail(error, errBuf);
  }
  c.type = Type::EnvParam;
  c.envParam = p;
  c.value = v;
  return c;
}

// glide <voice 1-4> <ms 0-2000>
Command parseGlide(char tokens[][24], int n, const char** error) {
  if (n != 3) {
    snprintf(errBuf, sizeof(errBuf), "usage: glide <voice 1-4> <ms %g-%g>",
             0.0, (double)envp::kGlideMaxMs);
    return fail(error, errBuf);
  }
  Command c;
  c.type = Type::Glide;
  if (!parseVoice(tokens[1], &c.voice)) return fail(error, "voice must be 1-4");
  float v;
  if (!parseNumber(tokens[2], &v)) return fail(error, "value must be a number");
  // Negated comparison so NaN is rejected too. Fractional ms is allowed.
  if (!(v >= 0.0f && v <= envp::kGlideMaxMs)) {
    snprintf(errBuf, sizeof(errBuf), "glide must be %g-%g ms", 0.0, (double)envp::kGlideMaxMs);
    return fail(error, errBuf);
  }
  c.value = v;
  return c;
}

}  // namespace

Command parse(const char* line, const char** error) {
  Command c;
  if (error) *error = nullptr;

  char tokens[5][24];
  int n = tokenize(line, tokens, 5);
  if (n == 0) return c;  // None

  const char* verb = tokens[0];

  if (!strcmp(verb, "help")) { c.type = Type::Help; return c; }
  if (!strcmp(verb, "status")) { c.type = Type::Status; return c; }
  if (!strcmp(verb, "pots")) { c.type = Type::Pots; return c; }
  if (!strcmp(verb, "audio")) { c.type = Type::Audio; return c; }
  if (!strcmp(verb, "codec")) { c.type = Type::Codec; return c; }
  if (!strcmp(verb, "panic")) { c.type = Type::Panic; return c; }
  if (!strcmp(verb, "fx")) return parseFx(tokens, n, error);
  if (!strcmp(verb, "noteon")) return parseNoteOn(tokens, n, error);
  if (!strcmp(verb, "noteoff")) return parseNoteOff(tokens, n, error);
  if (!strcmp(verb, "env")) return parseEnv(tokens, n, error);
  if (!strcmp(verb, "glide")) return parseGlide(tokens, n, error);

  if (!strcmp(verb, "mode")) {
    if (n != 2) return fail(error, "usage: mode unison|poly");
    if (!strcmp(tokens[1], "unison")) c.flag = false;
    else if (!strcmp(tokens[1], "poly")) c.flag = true;
    else return fail(error, "mode must be unison or poly");
    c.type = Type::Mode;
    return c;
  }

  if (!strcmp(verb, "on") || !strcmp(verb, "off") || !strcmp(verb, "sel") || !strcmp(verb, "free")) {
    if (n != 2) return fail(error, "usage: <cmd> <voice 1-4>");
    if (!parseVoice(tokens[1], &c.voice)) return fail(error, "voice must be 1-4");
    c.type = !strcmp(verb, "on")    ? Type::On
           : !strcmp(verb, "off")   ? Type::Off
           : !strcmp(verb, "sel")   ? Type::Select
                                    : Type::Free;
    return c;
  }

  if (!strcmp(verb, "wave")) {
    if (n != 3) return fail(error, "usage: wave <voice 1-4> saw|square|tri");
    if (!parseVoice(tokens[1], &c.voice)) return fail(error, "voice must be 1-4");
    if (!strcmp(tokens[2], "saw")) c.wave = 0;
    else if (!strcmp(tokens[2], "square") || !strcmp(tokens[2], "sqr")) c.wave = 1;
    else if (!strcmp(tokens[2], "tri") || !strcmp(tokens[2], "triangle")) c.wave = 2;
    else return fail(error, "wave must be saw, square or tri");
    c.type = Type::Wave;
    return c;
  }

  if (!strcmp(verb, "freq") || !strcmp(verb, "note") || !strcmp(verb, "level") || !strcmp(verb, "detune")) {
    if (n != 3) return fail(error, "usage: <cmd> <voice 1-4> <value>");
    if (!parseVoice(tokens[1], &c.voice)) return fail(error, "voice must be 1-4");
    if (!parseNumber(tokens[2], &c.value)) return fail(error, "value must be a number");

    if (!strcmp(verb, "freq")) {
      if (c.value < 1.0f || c.value > 12000.0f) return fail(error, "freq must be 1-12000 Hz");
      c.type = Type::Freq;
    } else if (!strcmp(verb, "note")) {
      if (c.value < 0.0f || c.value > 127.0f) return fail(error, "note must be 0-127");
      c.type = Type::Note;
    } else if (!strcmp(verb, "level")) {
      if (c.value < 0.0f || c.value > 1.0f) return fail(error, "level must be 0-1");
      c.type = Type::Level;
    } else {
      if (c.value < -100.0f || c.value > 100.0f) return fail(error, "detune must be -100..100 cents");
      c.type = Type::Detune;
    }
    return c;
  }

  if (!strcmp(verb, "sync")) {
    if (n != 2) return fail(error, "usage: sync phase|tempo");
    if (!strcmp(tokens[1], "phase")) c.flag = false;
    else if (!strcmp(tokens[1], "tempo")) c.flag = true;
    else return fail(error, "sync must be phase or tempo");
    c.type = Type::Sync;
    return c;
  }

  return fail(error, "unknown command (try: help)");
}

}  // namespace cmd
