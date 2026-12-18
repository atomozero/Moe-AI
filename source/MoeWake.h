// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Wake word: "Hey Moe" instead of a click
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//

#ifndef MOE_WAKE_H
#define MOE_WAKE_H


#include <Locker.h>
#include <Messenger.h>
#include <Window.h>
#include <vector>

class BButton;
class BMediaRecorder;
class BStringView;
struct media_format;
struct media_raw_audio_format;


// The wake word is spotted on the computer itself: the user records it
// a few times, then each short burst of speech heard is compared with
// those recordings (MFCC features and dynamic time warping). Nothing
// heard leaves the computer; only the question after it goes to the
// assistant, as after a click.
namespace MoeWake {
  static const int32 kCoefficients = 12;
  static const int32 kRecordings = 4;      // asked for when recording
  typedef std::vector<float> Features;     // frames x kCoefficients

  void  Extract(const int16* pcm, size_t count, Features& out);
  float Distance(const Features& a, const Features& b);
  // The threshold for a set of recordings, from how much they differ
  float Threshold(const std::vector<Features>& recordings);

  bool  Load(std::vector<Features>& recordings, float* threshold);
  bool  Save(const std::vector<Features>& recordings, float threshold);
  // Adds a line to wake_history, a record of what the detector heard
  // and whether a question followed, to tune it on real use: numbers
  // only, no sound. Kept under about 200 KB.
  void  History(const char* line);
  bool  IsEnabled(void);
  void  SetEnabled(bool enabled);
}


// Always listening, while enabled: sends MOE_WAKE_SEGMENT ("pcm",
// 16 kHz mono int16) to the target for every short burst of speech
// followed by a pause. Runs in the media thread; the comparison is
// done by the target.
class MoeWakeListener
{
public:
  MoeWakeListener(BMessenger target);
  ~MoeWakeListener(void);

  status_t Start(void);
  void     Stop(void);
  bool     IsRunning(void) const { return fRecorder != NULL; }

private:
  static void _Process(void* cookie, bigtime_t time, void* data,
                       size_t size, const media_format& format);
  void     _Feed(const void* data, size_t size,
                 const media_raw_audio_format& format);
  void     _Frame(float rms);

  BMessenger          fTarget;
  BMediaRecorder*     fRecorder;
  BLocker             fLock;
  double              fPos;
  float               fAcc;
  int32               fAccCount;
  float               fLastIn, fLastOut;
  int32               fWarmup;
  // The last seconds, as a ring
  std::vector<int16>  fRing;
  int64               fWritten;          // samples since Start
  // 10 ms frames: room level, and the burst being heard
  double              fFrameEnergy;
  int32               fFrameCount;
  int32               fFrames;
  float               fFloor;
  bool                fSpeech;
  int32               fLoudRun, fQuietRun;
  int64               fBurstStart;       // in samples
  int64               fBurstEnd;
  bool                fTooLong;
};


// Records the wake word a few times, then saves it
class MoeWakeRecordWindow : public BWindow
{
public:
  MoeWakeRecordWindow(BMessenger notify);

  virtual void MessageReceived(BMessage* msg);
  virtual bool QuitRequested(void);

private:
  void _Update(void);

  BMessenger   fNotify;
  BStringView* fStatus;
  BStringView* fCount;
  BButton*     fCancel;
  std::vector<MoeWake::Features> fRecordings;
  bool         fDone;
};


#endif
