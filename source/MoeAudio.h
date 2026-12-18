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

#ifndef MOE_AUDIO_H
#define MOE_AUDIO_H


#include <DataIO.h>
#include <Autolock.h>
#include <Locker.h>
#include <Messenger.h>
#include <String.h>

class BMediaRecorder;
class BSoundPlayer;
struct media_format;
struct media_raw_audio_format;


// Base64, for audio and images in JSON requests
void moe_base64_encode(const void* data, size_t size, BString& out);
bool moe_base64_decode(const char* text, size_t length, BMallocIO& out);

// A WAV file (16-bit PCM) around raw samples
void moe_make_wav(const int16* samples, size_t count, uint32 rate,
                  uint16 channels, BMallocIO& out);


// Records the microphone as 16 kHz mono, in memory only. It listens to
// the room for a moment first, then decides that the user has finished
// speaking after a pause, and posts MOE_VOICE_HEARD to the target.
class MoeVoiceRecorder
{
public:
  static const uint32 kRate = 16000;

  MoeVoiceRecorder(BMessenger target);
  ~MoeVoiceRecorder(void);

  status_t Start(void);
  // Stops recording; returns true if something was said, and the
  // samples recorded so far.
  bool     Finish(BMallocIO& pcm);
  bool     IsRecording(void) const { return fRecording; }

private:
  static int32    _EndQuietFrames(void);
  static void _Process(void* cookie, bigtime_t time, void* data,
                       size_t size, const media_format& format);
  void     _Feed(const void* data, size_t size,
                 const media_raw_audio_format& format);
  void     _Frame(float rms);
  void     _Judge(float rms);

  BMessenger      fTarget;
  BMediaRecorder* fRecorder;
  bool            fRecording;
  BLocker         fLock;
  BMallocIO       fPcm;

  // 44.1 (or whatever) kHz -> 16 kHz: average of the input samples
  // that fall into each output sample
  double          fPos;
  float           fAcc;
  int32           fAccCount;
  // The microphone starts with a loud thump that fades in about a
  // second: a DC blocker, and the first samples are dropped
  float           fLastIn, fLastOut;
  int32           fWarmup;

  // Voice detection on 20 ms frames
  double          fFrameEnergy;
  int32           fFrameCount;
  int32           fFrames;
  float           fCalibration[25];
  float           fThreshold;
  bool            fSpeech;
  int32           fLoudRun, fQuietRun;
  int32           fEndQuietFrames;
  bool            fNotified;
};


// Plays a WAV file (16-bit PCM) from memory, then posts MOE_VOICE_PLAYED
class MoeVoicePlayer
{
public:
  MoeVoicePlayer(BMessenger target);
  ~MoeVoicePlayer(void);

  status_t Play(const void* wav, size_t size);
  void     Stop(void);

private:
  static void _Fill(void* cookie, void* buffer, size_t size,
                    const media_raw_audio_format& format);
  void        _TrimTail(uint16 channels, uint32 rate);

  BMessenger    fTarget;
  BSoundPlayer* fPlayer;
  BMallocIO     fPcm;
  size_t        fOffset;
  bool          fDone;
};


#endif
