// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Voice input and output
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <File.h>
#include <MediaRecorder.h>
#include <MediaRoster.h>
#include <SoundPlayer.h>
#include "MoeDefs.h"
#include "MoeAudio.h"
#include "MoeDebugLog.h"


static const char kB64[] =
  "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";


void
moe_base64_encode(const void* data, size_t size, BString& out)
{
  const uint8* in = (const uint8*)data;
  size_t outLen = (size + 2) / 3 * 4;
  int32 start = out.Length();
  char* p = out.LockBuffer(start + outLen + 1) + start;
  size_t i = 0;
  for (; i + 2 < size; i += 3) {
    uint32 v = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
    *p++ = kB64[v >> 18];
    *p++ = kB64[(v >> 12) & 63];
    *p++ = kB64[(v >> 6) & 63];
    *p++ = kB64[v & 63];
  }
  if (i < size) {
    uint32 v = in[i] << 16;
    if (i + 1 < size)
      v |= in[i + 1] << 8;
    *p++ = kB64[v >> 18];
    *p++ = kB64[(v >> 12) & 63];
    *p++ = i + 1 < size ? kB64[(v >> 6) & 63] : '=';
    *p++ = '=';
  }
  *p = '\0';
  out.UnlockBuffer(start + outLen);
}


bool
moe_base64_decode(const char* text, size_t length, BMallocIO& out)
{
  static int8 table[256];
  static bool ready = false;
  if (!ready) {
    memset(table, -1, sizeof(table));
    for (int i = 0; i < 64; i++)
      table[(uint8)kB64[i]] = i;
    ready = true;
  }

  out.SetSize(0);
  out.Seek(0, SEEK_SET);
  uint8 buffer[3072];
  size_t used = 0;
  uint32 v = 0;
  int bits = 0;
  for (size_t i = 0; i < length; i++) {
    uint8 c = text[i];
    if (c == '=')
      break;
    if (c == '\n' || c == '\r' || c == ' ' || c == '\\')
      continue;    // line breaks, also escaped ones ("\n" in JSON)
    if (c == 'n' && i > 0 && text[i - 1] == '\\')
      continue;
    if (table[c] < 0)
      return false;
    v = (v << 6) | table[c];
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      buffer[used++] = (v >> bits) & 0xff;
      if (used == sizeof(buffer)) {
        out.Write(buffer, used);
        used = 0;
      }
    }
  }
  out.Write(buffer, used);
  return true;
}


static void
_Put16(uint8* p, uint16 v)
{
  p[0] = v & 0xff;
  p[1] = v >> 8;
}


static void
_Put32(uint8* p, uint32 v)
{
  _Put16(p, v & 0xffff);
  _Put16(p + 2, v >> 16);
}


void
moe_make_wav(const int16* samples, size_t count, uint32 rate,
             uint16 channels, BMallocIO& out)
{
  uint32 bytes = count * 2;
  uint8 h[44];
  memcpy(h, "RIFF", 4);
  _Put32(h + 4, 36 + bytes);
  memcpy(h + 8, "WAVEfmt ", 8);
  _Put32(h + 16, 16);
  _Put16(h + 20, 1);                      // PCM
  _Put16(h + 22, channels);
  _Put32(h + 24, rate);
  _Put32(h + 28, rate * channels * 2);
  _Put16(h + 32, channels * 2);
  _Put16(h + 34, 16);
  memcpy(h + 36, "data", 4);
  _Put32(h + 40, bytes);

  out.SetSize(0);
  out.Seek(0, SEEK_SET);
  out.Write(h, sizeof(h));
#if B_HOST_IS_LENDIAN
  out.Write(samples, bytes);
#else
  for (size_t i = 0; i < count; i++) {
    uint8 s[2];
    _Put16(s, (uint16)samples[i]);
    out.Write(s, 2);
  }
#endif
}


// #pragma mark - MoeVoiceRecorder


// 20 ms frames at 16 kHz
static const int32 kFrameSamples = MoeVoiceRecorder::kRate / 50;
// While the microphone settles: kept, but not used to detect speech
static const int32 kWarmupSamples = MoeVoiceRecorder::kRate / 4;
// Then 0.5 s set the level of the room (TV, fan)
static const int32 kCalibrationFrames = 25;
// Speech: 3 loud frames in a row; end: 0.7 s of quiet after speech
// (voice_end_pause in the settings, in seconds, for who speaks slowly);
// give up after 7 s of nothing and stop after 15 s anyway
static const int32 kSpeechFrames = 3;
static const float kDefaultEndPause = 0.7f;
static const int32 kNoSpeechFrames = 350;
static const int32 kMaxFrames = 750;
static const float kMinThreshold = 0.025f;
// Louder than this is a voice close to the microphone, not the room
static const float kSpeechLevel = 0.06f;


MoeVoiceRecorder::MoeVoiceRecorder(BMessenger target)
  : fTarget(target),
    fRecorder(NULL),
    fRecording(false),
    fLock("MoeVoiceRecorder")
{
}


MoeVoiceRecorder::~MoeVoiceRecorder(void)
{
  BMallocIO dummy;
  Finish(dummy);
}


// The quiet that ends a question, in frames
int32
MoeVoiceRecorder::_EndQuietFrames(void)
{
  float seconds = kDefaultEndPause;
  BString path(MOE_CONFIG_DIRECTORY);
  path << "voice_end_pause";
  BFile file(path.String(), B_READ_ONLY);
  char text[16] = {};
  if (file.InitCheck() == B_OK && file.Read(text, sizeof(text) - 1) > 0) {
    float value = strtof(text, NULL);
    if (value >= 0.3f && value <= 5.0f)
      seconds = value;
  }
  return (int32)(seconds * 50 + 0.5f);
}


status_t
MoeVoiceRecorder::Start(void)
{
  if (fRecording)
    return B_BUSY;

  fPcm.SetSize(0);
  fPcm.Seek(0, SEEK_SET);
  fPos = 0;
  fAcc = 0;
  fAccCount = 0;
  fLastIn = fLastOut = 0;
  fWarmup = kWarmupSamples;
  fFrameEnergy = 0;
  fFrameCount = 0;
  fFrames = 0;
  fThreshold = kMinThreshold;
  fSpeech = false;
  fLoudRun = fQuietRun = 0;
  fNotified = false;
  fEndQuietFrames = _EndQuietFrames();

  BMediaRoster* roster = BMediaRoster::Roster();
  media_node input;
  if (roster == NULL || roster->GetAudioInput(&input) != B_OK)
    return B_DEVICE_NOT_FOUND;

  fRecorder = new BMediaRecorder("Moe voice", B_MEDIA_RAW_AUDIO);
  media_format format;
  format.type = B_MEDIA_RAW_AUDIO;
  format.u.raw_audio = media_raw_audio_format::wildcard;
  fRecorder->SetAcceptedFormat(format);
  fRecorder->SetHooks(_Process, NULL, this);

  media_output output;
  int32 count = 0;
  status_t status = roster->GetFreeOutputsFor(input, &output, 1, &count,
                                              B_MEDIA_RAW_AUDIO);
  if (status == B_OK && count < 1)
    status = B_BUSY;
  if (status == B_OK)
    status = fRecorder->Connect(input, &output, &format);
  if (status == B_OK)
    status = fRecorder->Start();
  if (status != B_OK) {
    delete fRecorder;
    fRecorder = NULL;
    return status;
  }
  fRecording = true;
  return B_OK;
}


bool
MoeVoiceRecorder::Finish(BMallocIO& pcm)
{
  if (fRecorder != NULL) {
    fRecorder->Stop();
    fRecorder->Disconnect();
    delete fRecorder;
    fRecorder = NULL;
  }
  fRecording = false;

  BAutolock lock(fLock);
  pcm.SetSize(0);
  pcm.Seek(0, SEEK_SET);
  pcm.Write(fPcm.Buffer(), fPcm.BufferLength());
  fPcm.SetSize(0);
  return fSpeech;
}


void
MoeVoiceRecorder::_Process(void* cookie, bigtime_t /*time*/, void* data,
                           size_t size, const media_format& format)
{
  ((MoeVoiceRecorder*)cookie)->_Feed(data, size, format.u.raw_audio);
}


void
MoeVoiceRecorder::_Feed(const void* data, size_t size,
                        const media_raw_audio_format& format)
{
  BAutolock lock(fLock);
  if (fNotified && fFrames >= kMaxFrames)
    return;

  uint32 sampleSize = format.format & 0xf;
  int32 channels = std::max((int32)format.channel_count, (int32)1);
  if (sampleSize == 0 || format.frame_rate <= 0)
    return;
  size_t frames = size / (sampleSize * channels);
  const uint8* p = (const uint8*)data;
  int16 out[512];
  int32 used = 0;

  for (size_t i = 0; i < frames; i++) {
    float sum = 0;
    for (int32 c = 0; c < channels; c++, p += sampleSize) {
      switch (format.format) {
        case media_raw_audio_format::B_AUDIO_FLOAT:
          sum += *(const float*)p;
          break;
        case media_raw_audio_format::B_AUDIO_INT:
          sum += *(const int32*)p / 2147483648.0f;
          break;
        case media_raw_audio_format::B_AUDIO_SHORT:
          sum += *(const int16*)p / 32768.0f;
          break;
        case media_raw_audio_format::B_AUDIO_UCHAR:
          sum += (*p - 128) / 128.0f;
          break;
        case media_raw_audio_format::B_AUDIO_CHAR:
          sum += *(const int8*)p / 128.0f;
          break;
      }
    }
    fAcc += sum / channels;
    fAccCount++;
    fPos += kRate;
    if (fPos < format.frame_rate)
      continue;
    fPos -= format.frame_rate;

    float s = fAcc / fAccCount;
    fAcc = 0;
    fAccCount = 0;
    // DC blocker, cut-off about 25 Hz; it starts from the first sample,
    // or the jump from 0 to the input's offset would be a click
    float in = s;
    if (fWarmup == kWarmupSamples)
      fLastIn = in;
    s = in - fLastIn + 0.99f * fLastOut;
    fLastIn = in;
    fLastOut = s;

    s = std::max(-1.0f, std::min(1.0f, s));
    if (fWarmup > 0) {
      // While the microphone settles the audio is kept, faded in over
      // 20 ms, but not used to tell speech from the room
      int32 done = kWarmupSamples - fWarmup;
      if (done < kFrameSamples)
        s *= (float)done / kFrameSamples;
      fWarmup--;
      out[used++] = (int16)lrintf(s * 32767);
      if (used == 512) {
        fPcm.Write(out, used * 2);
        used = 0;
      }
      continue;
    }

    out[used++] = (int16)lrintf(s * 32767);
    if (used == 512) {
      fPcm.Write(out, used * 2);
      used = 0;
    }

    fFrameEnergy += s * s;
    if (++fFrameCount == kFrameSamples) {
      _Frame(sqrt(fFrameEnergy / kFrameSamples));
      fFrameEnergy = 0;
      fFrameCount = 0;
    }
  }
  fPcm.Write(out, used * 2);
}


void
MoeVoiceRecorder::_Judge(float rms)
{
  if (rms > fThreshold) {
    fQuietRun = 0;
    if (++fLoudRun >= kSpeechFrames)
      fSpeech = true;
  } else {
    fLoudRun = 0;
    fQuietRun++;
  }
}


void
MoeVoiceRecorder::_Frame(float rms)
{
  int32 frame = fFrames++;
  bool done = false;

  if (frame < kCalibrationFrames) {
    // Nothing is judged until the level of the room is known: against
    // the bare minimum, a TV sounds like speech
    fCalibration[frame] = rms;
    if (frame < kCalibrationFrames - 1)
      return;

    // The level of the room: three times its median. But when the user
    // started talking right away, the median is their voice and all
    // after it would sound quiet (the question cut after a second):
    // then the threshold is kept under their voice.
    float sorted[kCalibrationFrames];
    memcpy(sorted, fCalibration, sizeof(sorted));
    std::sort(sorted, sorted + kCalibrationFrames);
    float median = sorted[kCalibrationFrames / 2];
    float low = sorted[kCalibrationFrames / 10];
    float high = sorted[kCalibrationFrames * 9 / 10];
    fThreshold = median * 3.0f;
    if (high > kSpeechLevel)
      fThreshold = std::min(fThreshold, std::max(high * 0.3f, low * 2.0f));
    fThreshold = std::max(kMinThreshold, fThreshold);

    // Now judge the first half second, in order
    for (int32 i = 0; i < kCalibrationFrames; i++)
      _Judge(fCalibration[i]);
  } else {
    _Judge(rms);
  }

  if (fSpeech && fQuietRun >= fEndQuietFrames)
    done = true;
  else if (!fSpeech && fFrames >= kNoSpeechFrames)
    done = true;
  else if (fFrames >= kMaxFrames)
    done = true;

  if (done && !fNotified) {
    fNotified = true;
    fTarget.SendMessage(MOE_VOICE_HEARD);
  }
}


// #pragma mark - MoeVoicePlayer


MoeVoicePlayer::MoeVoicePlayer(BMessenger target)
  : fTarget(target),
    fPlayer(NULL),
    fOffset(0),
    fDone(false)
{
}


MoeVoicePlayer::~MoeVoicePlayer(void)
{
  Stop();
}


static uint32
_Get32(const uint8* p)
{
  return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32)p[3] << 24);
}


status_t
MoeVoicePlayer::Play(const void* wav, size_t size)
{
  Stop();

  // RIFF chunks: "fmt " for the format, "data" for the samples
  const uint8* p = (const uint8*)wav;
  if (size < 12 || memcmp(p, "RIFF", 4) != 0 || memcmp(p + 8, "WAVE", 4))
    return B_BAD_DATA;
  uint16 channels = 0, bits = 0, tag = 0;
  uint32 rate = 0;
  const uint8* samples = NULL;
  size_t sampleBytes = 0;
  for (size_t pos = 12; pos + 8 <= size;) {
    uint32 length = _Get32(p + pos + 4);
    const uint8* chunk = p + pos + 8;
    size_t avail = size - pos - 8;
    if (memcmp(p + pos, "fmt ", 4) == 0 && avail >= 16) {
      tag = chunk[0] | (chunk[1] << 8);
      channels = chunk[2] | (chunk[3] << 8);
      rate = _Get32(chunk + 4);
      bits = chunk[14] | (chunk[15] << 8);
    } else if (memcmp(p + pos, "data", 4) == 0) {
      samples = chunk;
      sampleBytes = std::min((size_t)length, avail);
      break;
    }
    pos += 8 + length + (length & 1);
  }
  if (tag != 1 || bits != 16 || channels == 0 || rate == 0
      || samples == NULL)
    return B_BAD_DATA;

  fPcm.SetSize(0);
  fPcm.Seek(0, SEEK_SET);
  fPcm.Write(samples, sampleBytes & ~(size_t)(channels * 2 - 1));
  _TrimTail(channels, rate);
  fOffset = 0;
  fDone = false;

  media_raw_audio_format format;
  format = media_raw_audio_format::wildcard;
  format.frame_rate = rate;
  format.channel_count = channels;
  format.format = media_raw_audio_format::B_AUDIO_SHORT;
  format.byte_order = B_MEDIA_LITTLE_ENDIAN;
  format.buffer_size = 2048;

  fPlayer = new BSoundPlayer(&format, "Moe voice", _Fill, NULL, this);
  status_t status = fPlayer->InitCheck();
  if (status == B_OK)
    status = fPlayer->Start();
  if (status != B_OK) {
    delete fPlayer;
    fPlayer = NULL;
    return status;
  }
  fPlayer->SetHasData(true);
  return B_OK;
}


// Some speech models end their audio with a burst of loud noise after the
// last word: when the last half second has a quiet moment followed by
// clipped samples, the sound ends at that quiet moment. The end then fades
// out, so that it does not click.
void
MoeVoicePlayer::_TrimTail(uint16 channels, uint32 rate)
{
  int16* pcm = (int16*)fPcm.Buffer();
  size_t frames = fPcm.BufferLength() / (channels * 2);
  size_t window = std::max((uint32)1, rate / 50);
  size_t tail = std::min(frames, (size_t)(rate / 2));
  if (frames < window * 4)
    return;

  size_t quietEnd = 0;
  bool clipped = false;
  for (size_t start = frames - tail; start + window <= frames;
       start += window) {
    int peak = 0;
    for (size_t i = start * channels; i < (start + window) * channels; i++)
      peak = std::max(peak, abs((int)pcm[i]));
    if (peak < 2000)
      quietEnd = start + window;
    else if (peak >= 30000 && quietEnd != 0) {
      clipped = true;
      break;
    }
  }
  if (clipped && quietEnd < frames) {
    moe_log("voice", "cut %.2f s of noise at the end",
            (frames - quietEnd) / (float)rate);
    frames = quietEnd;
    fPcm.SetSize(frames * channels * 2);
    pcm = (int16*)fPcm.Buffer();
  }

  size_t fade = std::min(frames, (size_t)(rate / 100));
  for (size_t f = 0; f < fade; f++) {
    float gain = f / (float)fade;
    for (uint16 c = 0; c < channels; c++) {
      int16& sample = pcm[(frames - 1 - f) * channels + c];
      sample = (int16)(sample * gain);
    }
  }
}


void
MoeVoicePlayer::Stop(void)
{
  if (fPlayer != NULL) {
    fPlayer->Stop();
    delete fPlayer;
    fPlayer = NULL;
  }
}


void
MoeVoicePlayer::_Fill(void* cookie, void* buffer, size_t size,
                      const media_raw_audio_format& /*format*/)
{
  MoeVoicePlayer* self = (MoeVoicePlayer*)cookie;
  size_t left = self->fPcm.BufferLength() - self->fOffset;
  size_t now = std::min(left, size);
  memcpy(buffer, (const uint8*)self->fPcm.Buffer() + self->fOffset, now);
  memset((uint8*)buffer + now, 0, size - now);
  self->fOffset += now;
  if (now < size && !self->fDone) {
    self->fDone = true;
    self->fTarget.SendMessage(MOE_VOICE_PLAYED);
  }
}
