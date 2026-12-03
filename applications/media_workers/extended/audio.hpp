#pragma once
#include "../video_stream.hpp"
#include "audio_processing/audio_intelligence.hpp"
namespace media_worker {
media::AudioObservation decode_extended_audio(const std::shared_ptr<FileSource>& source,std::size_t limit,unsigned selection);
}
