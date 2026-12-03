# Native audio qualification fixtures

The source `stereo-tone.flac` is a locally generated two-second, 48 kHz,
two-channel 16-bit sine signal. Its two channels each have an independent
reference RMS of approximately 0.08837. No third-party recording is included.
The derived containers exercise the Windows isolated Media Foundation decoder,
not a claim of high-depth output fidelity: the current analysis output is PCM16.

With FFmpeg 7.1.5, regenerate each derivative from the pinned FLAC source:

```sh
ffmpeg -i stereo-tone.flac -c:a pcm_s24le stereo-tone-24.wav
ffmpeg -i stereo-tone.flac -c:a pcm_f32le stereo-tone-float.wav
ffmpeg -i stereo-tone.flac -c:a libmp3lame -b:a 192k stereo-tone.mp3
ffmpeg -i stereo-tone.flac -c:a aac -b:a 192k -movflags +faststart stereo-tone.m4a
```

The C++ test pins SHA-256 for all five sources and checks native worker
decoding, stereo selection, duration, repeatability, source immutability and
corrupt FLAC rejection. Lossy codec frame padding is allowed within 1,000
samples on the lower bound and 2,000 on the upper bound; both channels' RMS
must match the decoded independent PCM reference within the test tolerance.
