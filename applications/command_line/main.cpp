#include "similarity_search/duplicates.hpp"
#include "execution_runtime/platform_resources.hpp"
#include "execution_runtime/io_scheduler.hpp"
#include "file_transactions/rename_plan.hpp"
#include "similarity_search/workspace_index.hpp"
#include "image_processing/image_intelligence.hpp"
#include "image_processing/image_route.hpp"
#include "professional_media/typed_rgb_projection.hpp"
#include "image_processing/native_tiff_ipc.hpp"
#include "image_processing/image_review_frames.hpp"
#include "video_processing/video_intelligence.hpp"
#include "video_processing/video_review.hpp"
#include "video_processing/long_video_review.hpp"
#include "video_processing/variable_speed_review.hpp"
#include "video_processing/edit_review.hpp"
#include "video_processing/temporal_diagnostics.hpp"
#include "video_processing/frame_cadence.hpp"
#include "perceptual_quality/natural_statistics.hpp"
#include "audio_processing/audio_intelligence.hpp"
#include "audio_processing/audio_mos_features.hpp"
#include "professional_media/av_audit.hpp"
#include "perceptual_quality/quality_analysis.hpp"
#include "perceptual_quality/perceptual_reference.hpp"
#include "system_security/path_policy.hpp"
#include "storage_engine/image_format_registry.hpp"
#include "storage_engine/audio_format_registry.hpp"
#include "storage_engine/file_reader.hpp"
#include "image_processing/image_sequence_ipc.hpp"
#include "image_processing/image_sequence_analysis.hpp"
#include "perceptual_quality/native_tiff_statistics.hpp"
#include "professional_media/exr_blocks.hpp"
#include "professional_media/exr_structured_review.hpp"
#include "professional_media/raw_mosaic.hpp"
#include <memory>
#include <chrono>
#include <sstream>
#include <iomanip>
#include <charconv>
#include <iostream>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <cstdio>
#endif

namespace fs = std::filesystem;
namespace {
void print_path(std::ostream& stream, const fs::path& path) {
    const auto value = path.u8string();
    stream.write(reinterpret_cast<const char*>(value.data()),
                 static_cast<std::streamsize>(value.size()));
}
void issues(const std::vector<media::ScanIssue>& list) {
    for (const auto& issue : list) {
        print_path(std::cerr, issue.path);
        std::cerr << ": " << issue.message << '\n';
    }
}
unsigned worker_count(const fs::path& argument) {
    const auto s = argument.string();
    unsigned value{};
    const auto result = std::from_chars(s.data(), s.data() + s.size(), value);
    if (result.ec != std::errc{} || result.ptr != s.data() + s.size() || value < 1 || value > 64)
        throw std::invalid_argument("Worker count must be between 1 and 64");
    return value;
}
std::uint64_t unsigned_value(const fs::path& argument){
    const auto s=argument.string();
    std::uint64_t n{};
    const auto result=std::from_chars(s.data(),s.data()+s.size(),n);
    if(result.ec!=std::errc{}||result.ptr!=s.data()+s.size())throw std::invalid_argument("Invalid unsigned value");
    return n;
}
void print_settings(const media::SettingsSnapshot& s){
    std::cout<<"Generation: "<<s.generation<<"\nWorkers: "<<s.value.workers
        <<"\nGlobal I/O: "<<s.value.io_global<<"\nPer-volume I/O: "<<s.value.io_per_volume
        <<"\nDatabase pages: "<<s.value.database_pages<<'\n';
}
void json_string(std::string_view value){
    std::cout<<'"';
    constexpr char hex[]="0123456789abcdef";
    for(char raw:value){
        const auto c=static_cast<unsigned char>(raw);
        if(c=='"'||c=='\\')std::cout<<'\\'<<static_cast<char>(c);
        else if(c<32)std::cout<<"\\u00"<<hex[c>>4]<<hex[c&15];
        else std::cout<<static_cast<char>(c);
    }
    std::cout<<'"';
}
int run(const std::vector<fs::path>& args);
int thumbnail_broker(const std::vector<fs::path>& args){
    // A trusted broker may live across requests; untrusted codecs never do.
    // The command family and worker identity are fixed at process creation.
    if(args.size()!=6||(args[5]!="image"&&args[5]!="video"))
        throw std::invalid_argument("Invalid thumbnail broker configuration");
    const bool video=args[5]=="video";
    for(unsigned request=0;request<64;++request){
        std::string line;
        for(int c; (c=std::cin.get())!=std::char_traits<char>::eof()&&c!='\n';){
            if(line.size()>=256*1024)return 2;
            line.push_back(static_cast<char>(c));
        }
        if(line.empty())return std::cin.eof()?0:2;
        if(std::cin.eof())return 2;
        if(line.back()=='\r')line.pop_back();
        const auto split=line.find(' ');
        if(split==std::string::npos||split+1>=line.size())return 2;
        const auto mode=line.substr(0,split);
        const auto hex=line.substr(split+1);
        if(hex.size()%2||(video&&mode!="full")||(!video&&mode!="full"&&mode!="scaled"&&mode!="stream"))return 2;
        const auto digit=[](char c)->unsigned{
            if(c>='0'&&c<='9')return static_cast<unsigned>(c-'0');
            if(c>='a'&&c<='f')return static_cast<unsigned>(c-'a'+10);
            throw std::invalid_argument("Invalid thumbnail path encoding");
        };
        std::u8string source;
        source.reserve(hex.size()/2);
        for(std::size_t i=0;i<hex.size();i+=2){
            const auto value=digit(hex[i])*16+digit(hex[i+1]);
            if(!value)return 2;
            source.push_back(static_cast<char8_t>(value));
        }
        std::vector<fs::path> call{
            video?"video-preview-appcontainer":mode=="scaled"?"image-thumbnail-appcontainer":
                mode=="stream"?"image-thumbnail-stream-appcontainer":"image-preview-appcontainer",
            args[1],args[2],args[3],args[4],fs::path(source)};
        std::ostringstream capture;
        int result=1;
        {
            struct Restore{
                std::streambuf* old;
                ~Restore(){std::cout.rdbuf(old);}
            } restore{std::cout.rdbuf(capture.rdbuf())};
            try{result=run(call);}catch(const std::exception& error){
                std::cerr<<"Thumbnail request failed: "<<error.what()<<'\n';
            }
        }
        auto response=capture.str();
        if(!response.empty()&&response.back()=='\n')response.pop_back();
        if(result||response.empty()||response.size()>1024*1024||response.find('\n')!=std::string::npos)response="{}";
        std::cout<<response<<'\n'<<std::flush;
        if(!std::cout)return 3;
    }
    return 0;
}
int run(const std::vector<fs::path>& args) {
    if(!args.empty()&&args[0]=="thumbnail-broker")return thumbnail_broker(args);
#ifdef _WIN32
    // Stage only explicitly read-only, single-source commands. Never use
    // legacy exFAT identity for inventory, persistent indexing or mutation.
    const bool snapshot_allowed=(args.size()==9&&args[0]=="video-contact-page-appcontainer")||
        (args.size()==6&&(args[0]=="image-preview-appcontainer"||args[0]=="image-thumbnail-appcontainer"||args[0]=="image-thumbnail-stream-appcontainer"||args[0]=="video-preview-appcontainer"||
        args[0]=="image-rgb-appcontainer"||args[0]=="image-color-managed-rgb-appcontainer"||
        args[0]=="image-quality-appcontainer"||args[0]=="video-quality-appcontainer"||
        args[0]=="video-quality-dense-appcontainer"||args[0]=="video-quality-with-audio-appcontainer"||
        args[0]=="dashboard-image-signature-appcontainer"||args[0]=="dashboard-video-signature-appcontainer"||args[0]=="dashboard-audio-signature-appcontainer"||
        args[0]=="av-audit-appcontainer"||args[0]=="audio-quality-appcontainer"||args[0]=="video-quality-all-frames-appcontainer"||
        args[0]=="video-quality-all-frames-stream-appcontainer"||
        args[0]=="image-sequence-analysis-jsonl-appcontainer"||args[0]=="image-sequence-jsonl-appcontainer"||
        args[0]=="image-native-raw-jsonl-appcontainer"||args[0]=="image-native-exr-jsonl-appcontainer"||
        args[0]=="image-native-tiff-jsonl-appcontainer"||args[0]=="image-native-compressed-tiff-jsonl-appcontainer"||
        args[0]=="image-native-dng-blocks-jsonl-appcontainer"||
        args[0]=="image-native-pfm-jsonl-appcontainer"||args[0]=="image-native-rgbe-jsonl-appcontainer"||
        args[0]=="image-native-psd-jsonl-appcontainer"||args[0]=="image-native-jxr-jsonl-appcontainer"||
        args[0]=="audio-fingerprint-appcontainer"||args[0]=="video-inspect-appcontainer"||
        args[0]=="video-paged-summary-appcontainer"))||
        (args.size()==7&&(args[0]=="audio-channel-fingerprint-appcontainer"||args[0]=="video-paged-summary-appcontainer"));
    const bool pair_allowed=(args.size()==7&&(args[0]=="image-sequence-compare-appcontainer"||
        args[0]=="image-reference-quality-appcontainer"||args[0]=="audio-compare-appcontainer"||
        args[0]=="image-compare-appcontainer"||args[0]=="video-compare-appcontainer"||
        args[0]=="video-review-appcontainer"||args[0]=="video-variable-review-appcontainer"||
        args[0]=="video-review-with-audio-appcontainer"))||
        (args.size()==9&&(args[0]=="video-cross-rate-review-appcontainer"||args[0]=="video-edit-review-appcontainer"));
    if(pair_allowed&&(media::ReadOnlyMediaSnapshot::is_exfat(args[5])||media::ReadOnlyMediaSnapshot::is_exfat(args[6]))){
        std::unique_ptr<media::ReadOnlyMediaSnapshot> left,right;
        auto staged=args;
        if(media::ReadOnlyMediaSnapshot::is_exfat(args[5])){
            left=std::make_unique<media::ReadOnlyMediaSnapshot>(args[5],args[1]);
            staged[5]=left->path();
        }
        if(media::ReadOnlyMediaSnapshot::is_exfat(args[6])){
            right=std::make_unique<media::ReadOnlyMediaSnapshot>(args[6],args[1]);
            staged[6]=right->path();
        }
        return run(staged);
    }
    if(snapshot_allowed&&media::ReadOnlyMediaSnapshot::is_exfat(args[5])){
        media::ReadOnlyMediaSnapshot snapshot(args[5],args[1]);
        if(media::ReadOnlyMediaSnapshot::is_exfat(snapshot.path()))
            throw std::runtime_error("Snapshot requires a workspace with native file identity");
        auto staged=args;staged[5]=snapshot.path();
        return run(staged);
    }
#endif
    if(args.size()==1&&args[0]=="image-capabilities-json"){
        for(const auto& item:media::image_format_registry){
            std::cout<<"{\"extension\":\"";
            const auto value=item.extension;
            std::cout.write(reinterpret_cast<const char*>(value.data()),static_cast<std::streamsize>(value.size()));
            std::cout<<"\",\"format\":\""<<item.format<<"\",\"capability\":\"";
#ifdef _WIN32
            std::cout<<(item.native_rgb8_single_frame?"native_rgb8_single_frame":"inventory_only");
#else
            std::cout<<(item.extension==u8".bmp"?"native_rgb8_single_frame":"inventory_only");
#endif
            std::cout<<"\",\"hdr_color_preserved\":false,\"metadata_preserved\":false";
#ifdef _WIN32
            bool sequence=value==u8".gif"||value==u8".png"||value==u8".apng"||
                value==u8".webp"||value==u8".tif"||value==u8".tiff";
#ifdef MEDIA_SEQUENCE_EXTENDED_SDK
            sequence=sequence||value==u8".jxl"||value==u8".heic"||value==u8".heif"||value==u8".avif"||
                value==u8".heics"||value==u8".heifs"||value==u8".avifs";
#endif
            const auto route=media::image_route(value,media::professional_raw_available);
            std::cout<<",\"normal_route\":\""<<media::route_name(route.still)<<"\",\"sequence_backend_implemented\":"<<(sequence?"true":"false");
#else
            std::cout<<",\"sequence_backend_implemented\":false";
#endif
            std::cout<<",\"sequence_release_accepted\":false}\n";
        }
        return 0;
    }
    if(args.size()==2&&args[0]=="review-inventory-jsonl"){
        // Stateless inventory: hash locked bytes, not a persistent file identity.
        // Existing identity-bearing inventory commands retain their strict policy.
        const auto root=media::checked_absolute_path(args[1]);
        std::size_t count=0;
        auto last_progress=std::chrono::steady_clock::now();
        std::cerr<<"MI_SCAN_PROGRESS {\"stage\":\"Reading media\",\"done\":0}\n";
        const auto result=media::scan_stream(root,[&](const media::MediaFile& file){
            // AppleDouble resource-fork sidecars inherit the real media file's
            // extension but contain metadata, not decodable media content.
            if(file.path.filename().u8string().starts_with(u8"._"))return true;
            const auto* format=media::find_format(file.path.extension().u8string());
            if(!format)return true;
#ifdef _WIN32
            const auto evidence=media::ReadOnlyMediaSnapshot::hash_source(file.path);
            if(evidence.size!=file.size)throw std::runtime_error("Review inventory source size changed");
#else
            const auto evidence=media::fingerprint(file.path);
            if(evidence.identity.size!=file.size)throw std::runtime_error("Review inventory source size changed");
#endif
            const auto relative=file.path.lexically_relative(root).generic_u8string();
            std::cout<<"{\"kind\":\"file\",\"path\":";
            json_string({reinterpret_cast<const char*>(relative.data()),relative.size()});
            std::cout<<",\"media\":";
            json_string(format->family==media::FormatFamily::image?"image":format->family==media::FormatFamily::video?"video":"audio");
            std::cout<<",\"bytes\":"<<file.size<<",\"sha256\":";
            json_string(evidence.sha256);
            std::cout<<",\"review_only\":true,\"mutation_authorized\":false}\n";
            ++count;
            const auto now=std::chrono::steady_clock::now();
            if(now-last_progress>=std::chrono::seconds(1)){
                std::cerr<<"MI_SCAN_PROGRESS {\"stage\":\"Reading media\",\"done\":"<<count<<"}\n";
                last_progress=now;
            }
            return true;
        });
        if(!result.complete()){issues(result.issues);return 1;}
        std::cerr<<"MI_SCAN_PROGRESS {\"stage\":\"Reading media\",\"done\":"<<count<<"}\n";
        std::cout<<"{\"kind\":\"footer\",\"complete\":true,\"review_only\":true,\"mutation_authorized\":false,\"files\":"<<count
            <<",\"skipped_links\":"<<result.skipped_links<<"}\n";
        return 0;
    }
    if(args.size()==2&&(args[0]=="inventory-jsonl"||args[0]=="audio-inventory-jsonl")){
        const bool audio_inventory=args[0]=="audio-inventory-jsonl";
        const auto root=fs::absolute(args[1]).lexically_normal();
        std::size_t count{};
        const auto result=media::scan_stream(root,[&](const media::MediaFile& file){
            if(file.path.filename().u8string().starts_with(u8"._"))return true;
            if(audio_inventory){
                auto ext=file.path.extension().u8string();
                for(auto& ch:ext)if(ch>=u8'A'&&ch<=u8'Z')ch=static_cast<char8_t>(ch-u8'A'+u8'a');
                if(!media::audio_extension(ext))return true;
            }else if(file.kind==media::MediaKind::other)return true;
            const auto fp=media::fingerprint(file.path);
            if(fp.identity.size!=file.size)throw std::runtime_error("Discovery identity changed");
            const auto relative=file.path.lexically_relative(root).generic_u8string();
            std::cout<<"{\"kind\":\"file\",\"path\":";
            json_string({reinterpret_cast<const char*>(relative.data()),relative.size()});
            std::cout<<",\"media\":\""<<(audio_inventory?"audio":file.kind==media::MediaKind::image?"image":"video")<<"\",\"sha256\":";
            json_string(fp.sha256);
            std::cout<<",\"identity\":\""<<fp.identity.volume<<':';
            constexpr char hex[]="0123456789abcdef";
            for(auto b:fp.identity.object)std::cout<<hex[b>>4]<<hex[b&15];
            std::cout<<':'<<fp.identity.size<<':'<<fp.identity.modified<<':'<<fp.identity.modified_fraction
                <<':'<<fp.identity.changed<<':'<<fp.identity.changed_fraction<<"\"}\n";
            ++count;return true;
        });
        if(!result.complete()){issues(result.issues);return 1;}
        std::cout<<"{\"kind\":\"footer\",\"complete\":true,\"files\":"<<count
            <<",\"skipped_links\":"<<result.skipped_links<<"}\n";
        return 0;
    }
    if(args.size()==2&&args[0]=="verify-migration-fixture"){
        const auto layout=media::open_workspace_layout(args[1]);
        const auto fixture=layout.cache/"migration-fixture.sqlite";
        // This operation may migrate the explicitly staged disposable copy.
        // Never accept an arbitrary user database filename.
        if(!fs::is_regular_file(fs::symlink_status(fixture)))
            throw std::runtime_error("Migration fixture copy does not exist");
        media::FingerprintCache cache(fixture,media::DatabaseOpenPolicy::trusted_shared);
        cache.verify_database();
        std::cout<<"Migration fixture integrity verified.\n";
        return 0;
    }
    if(args.size()==2&&args[0]=="storage-probe"){
        const auto storage=media::observe_storage_identity(args[1]);
        const auto capacity=media::discover_storage(args[1]);
        std::cout<<"{\"volume\":"<<storage.volume<<",\"topology_complete\":"
            <<(storage.topology.complete?"true":"false")<<",\"available_bytes\":"<<capacity.available
            <<",\"capacity_bytes\":"<<capacity.capacity<<",\"disks\":[";
        bool first=true;
        for(const auto& disk:storage.topology.disks){
            if(!first)std::cout<<',';
            first=false;
            const char* medium="unknown";
            switch(disk.medium){
                case media::StorageMedium::rotating:medium="rotating";break;
                case media::StorageMedium::solid_state:medium="solid_state";break;
                case media::StorageMedium::nvme:medium="nvme";break;
                case media::StorageMedium::unknown:break;
            }
            std::cout<<"{\"disk_number\":"<<disk.disk_number<<",\"medium\":\""<<medium<<"\"}";
        }
        std::cout<<"]}\n";
        return 0;
    }
    if(args.size()==6&&args[0]=="image-native-raw-jsonl-appcontainer"){
        namespace raw=media::native_raw;
        namespace tiff=media::native_tiff;
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto before=media::fingerprint(args[5]);
        std::unique_ptr<tiff::StatisticsBuilder> stats;
        std::vector<std::string> records;
        const auto meta=raw::visit_in_worker(args[2],expected,layout.temporary,args[5],
            [&](const raw::Metadata& m,const raw::Block& b){
                const tiff::Page page{0,m.width,m.height,1,m.bits,m.format,1,1,true,{},0};
                if(!stats)stats=std::make_unique<tiff::StatisticsBuilder>(page);
                stats->append({page,{0,b.first_row,m.width,b.rows},b.samples});
                std::vector<std::byte> copy(b.samples.begin(),b.samples.end());
                std::ostringstream record;
                record<<"{\"kind\":\"raw_block\",\"first_row\":"<<b.first_row<<",\"rows\":"<<b.rows
                    <<",\"bytes\":"<<copy.size()<<",\"sha256\":\""<<media::sha256_bytes(copy)<<"\"}";
                records.push_back(record.str());
            });
        if(!stats||!media::audit_unchanged(args[5],before))throw std::runtime_error("RAW evidence incomplete or source changed");
        const auto result=stats->finish();const auto& sample=result.channel[0];
        std::cout<<std::setprecision(17)<<"{\"schema\":1,\"kind\":\"raw_metadata\",\"width\":"<<meta.width
            <<",\"height\":"<<meta.height<<",\"left_margin\":"<<meta.left<<",\"top_margin\":"<<meta.top
            <<",\"active_width\":"<<meta.active_width<<",\"active_height\":"<<meta.active_height
            <<",\"bits\":"<<meta.bits<<",\"sample_format\":"<<meta.format<<",\"filters\":"<<meta.filters
            <<",\"colors\":"<<meta.colors<<",\"libraw_flip\":"<<meta.flip
            <<",\"black\":"<<meta.black<<",\"white\":"<<meta.white
            <<",\"black_width\":"<<meta.black_width<<",\"black_height\":"<<meta.black_height;
        const auto array=[&](const char* label,const auto& values){
            std::cout<<",\""<<label<<"\":[";
            bool first=true;
            for(auto v:values){if(!first)std::cout<<',';first=false;std::cout<<+v;}
            std::cout<<']';
        };
        array("channel_black",meta.channel_black);array("black_pattern",meta.black_pattern);
        array("camera_wb",meta.camera_wb);array("daylight_wb",meta.daylight_wb);array("xtrans",meta.xtrans);
        std::cout<<",\"finite\":"<<sample.finite<<",\"nonfinite\":"<<sample.nonfinite;
        if(sample.finite)std::cout<<",\"min\":"<<sample.minimum<<",\"max\":"<<sample.maximum
            <<",\"mean\":"<<sample.mean<<",\"variance\":"<<sample.variance;
        else std::cout<<",\"min\":null,\"max\":null,\"mean\":null,\"variance\":null";
        std::cout<<"}\n";
        for(const auto& record:records)std::cout<<record<<'\n';
        std::cout<<"{\"schema\":1,\"kind\":\"footer\",\"complete\":true,\"review_only\":true,\"rows\":"<<meta.height
            <<",\"native_bytes\":"<<result.bytes<<",\"source_sha256\":\""<<before.sha256
            <<"\",\"sample_domain\":\"native_raw_single_plane\",\"sensor_unpack\":\"full_sensor\",\"color_managed\":false}\n";
        return 0;
    }
    if(args.size()==6&&args[0]=="image-native-exr-jsonl-appcontainer"){
        namespace exr=media::native_exr;
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto before=media::fingerprint(args[5]);
        std::vector<std::string> records;
        std::size_t evidence_bytes=0;
        const auto summary=exr::visit_in_worker(args[2],expected,layout.temporary,args[5],
            [&](const exr::Block& block){
                const auto& c=block.chunk;
                std::vector<std::byte> samples(block.data.begin(),block.data.end());
                std::ostringstream row;
                row<<std::setprecision(17)
                    <<"{\"schema\":1,\"kind\":\"channel_block\",\"part\":"<<c.part<<",\"chunk\":"<<c.index
                    <<",\"part_chunks\":"<<c.part_chunks<<",\"storage\":"<<c.storage
                    <<",\"level_x\":"<<c.level_x<<",\"level_y\":"<<c.level_y
                    <<",\"x\":"<<c.x<<",\"y\":"<<c.y<<",\"width\":"<<c.width<<",\"height\":"<<c.height
                    <<",\"channel\":"<<block.channel<<",\"channels\":"<<c.channels
                    <<",\"sample_type\":"<<block.type<<",\"x_sampling\":"<<block.x_sampling
                    <<",\"y_sampling\":"<<block.y_sampling<<",\"samples\":"<<block.samples<<",\"channel_name_hex\":\"";
                constexpr char hex[]="0123456789abcdef";
                for(char ch:block.name){
                    const auto v=static_cast<unsigned char>(ch);row<<hex[v>>4]<<hex[v&15u];
                }
                row<<"\",\"native_sha256\":\""<<media::sha256_bytes(samples)<<"\",\"native_bytes\":"<<samples.size();
                std::uint64_t finite=0,nonfinite=0;double minimum=0,maximum=0,mean=0,m2=0;
                media::native_tiff::Page sample_type{};
                sample_type.little_endian=true;
                sample_type.bits=block.type==1?16u:32u;
                sample_type.sample_format=block.type==0||block.type==exr::counts_type?1u:3u;
                const auto stride=exr::bytes_per_sample(block.type);
                for(std::size_t at=0;at<samples.size();at+=stride){
                    const auto v=media::native_tiff::sample_value(std::span<const std::byte>(samples).subspan(at,stride),sample_type);
                    if(!std::isfinite(v)){++nonfinite;continue;}
                    if(!finite)minimum=maximum=v;
                    else{minimum=std::min(minimum,v);maximum=std::max(maximum,v);}
                    ++finite;const auto delta=v-mean;mean+=delta/static_cast<double>(finite);m2+=delta*(v-mean);
                }
                if(!std::isfinite(mean)||!std::isfinite(m2))throw std::runtime_error("EXR statistics overflow");
                row<<",\"finite\":"<<finite<<",\"nonfinite\":"<<nonfinite;
                if(finite)row<<",\"min\":"<<minimum<<",\"max\":"<<maximum<<",\"mean\":"<<mean
                    <<",\"variance\":"<<std::max(0.,m2/static_cast<double>(finite));
                else row<<",\"min\":null,\"max\":null,\"mean\":null,\"variance\":null";
                row<<"}";
                auto text=row.str();
                if(text.size()>32u*1024u*1024u-evidence_bytes)
                    throw std::runtime_error("EXR evidence output budget");
                evidence_bytes+=text.size();records.push_back(std::move(text));
            });
        if(records.size()!=summary.records||!media::audit_unchanged(args[5],before))
            throw std::runtime_error("EXR evidence incomplete or source changed");
        for(const auto& record:records)std::cout<<record<<'\n';
        std::cout<<"{\"schema\":1,\"kind\":\"footer\",\"complete\":true,\"review_only\":true,\"parts\":"<<summary.parts
            <<",\"chunks\":"<<summary.chunks<<",\"records\":"<<summary.records<<",\"source_sha256\":\""
            <<before.sha256<<"\",\"sample_domain\":\"native_openexr\",\"color_managed\":false}\n";
        return 0;
    }
    if(args.size()==6&&(args[0]=="image-native-tiff-jsonl-appcontainer"||args[0]=="image-native-compressed-tiff-jsonl-appcontainer"||args[0]=="image-native-dng-blocks-jsonl-appcontainer"||
        args[0]=="image-native-pfm-jsonl-appcontainer"||args[0]=="image-native-rgbe-jsonl-appcontainer"||
        args[0]=="image-native-psd-jsonl-appcontainer"||args[0]=="image-native-jxr-jsonl-appcontainer")){
        const std::uint32_t codec=args[0]=="image-native-jxr-jsonl-appcontainer"?13u:
            args[0]=="image-native-psd-jsonl-appcontainer"?6u:
            args[0]=="image-native-rgbe-jsonl-appcontainer"?4u:
            args[0]=="image-native-pfm-jsonl-appcontainer"?3u:
            args[0]=="image-native-dng-blocks-jsonl-appcontainer"?2u:
            args[0]=="image-native-compressed-tiff-jsonl-appcontainer"?1u:0u;
        namespace tiff=media::native_tiff;
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto before=media::fingerprint(args[5]);
        std::unique_ptr<tiff::StatisticsBuilder> current;
        std::vector<tiff::PageStatistics> pages;
        const auto count=tiff::visit_in_worker(args[2],expected,layout.temporary,args[5],
            [&](const tiff::BlockView& block){
                if(!current||block.page.index!=pages.size()){
                    if(current)pages.push_back(current->finish());
                    if(block.page.index!=pages.size())throw std::runtime_error("TIFF statistics page order");
                    current=std::make_unique<tiff::StatisticsBuilder>(block.page);
                }
                current->append(block);
            },codec==6||codec==13?media::large_image_limits():media::WorkerLimits{256*1024*1024,600000,media::WorkerIsolation::app_container},{},codec);
        if(current)pages.push_back(current->finish());
        if(pages.size()!=count||!media::audit_unchanged(args[5],before))
            throw std::runtime_error("Native TIFF evidence incomplete or source changed");
        std::cout<<std::setprecision(17);
        for(const auto& stats:pages){
            const auto& p=stats.page;
            std::cout<<"{\"schema\":1,\"kind\":\"page\",\"index\":"<<p.index
                <<",\"width\":"<<p.width<<",\"height\":"<<p.height<<",\"channels\":"<<p.channels
                <<",\"bits\":"<<p.bits<<",\"sample_format\":"<<p.sample_format<<",\"orientation\":"<<p.orientation
                <<",\"photometric\":"<<p.photometric<<",\"little_endian\":"<<(p.little_endian?"true":"false")
                <<",\"pixels\":"<<stats.pixels<<",\"native_bytes\":"<<stats.bytes<<",\"statistics\":[";
            for(unsigned c=0;c<p.channels;++c){
                if(c)std::cout<<',';
                const auto& s=stats.channel[c];
                std::cout<<"{\"finite\":"<<s.finite<<",\"nonfinite\":"<<s.nonfinite<<",\"nan\":"<<s.nan
                    <<",\"positive_infinity\":"<<s.positive_infinity<<",\"negative_infinity\":"<<s.negative_infinity;
                if(s.finite)std::cout<<",\"min\":"<<s.minimum<<",\"max\":"<<s.maximum
                    <<",\"mean\":"<<s.mean<<",\"variance\":"<<s.variance;
                else std::cout<<",\"min\":null,\"max\":null,\"mean\":null,\"variance\":null";
                std::cout<<",\"horizontal_mad\":"<<s.horizontal_mean_absolute_difference
                    <<",\"vertical_mad\":"<<s.vertical_mean_absolute_difference
                    <<",\"horizontal_pairs\":"<<s.horizontal_pairs<<",\"vertical_pairs\":"<<s.vertical_pairs<<"}";
            }
            std::cout<<"]}\n";
        }
        std::cout<<"{\"schema\":1,\"kind\":\"footer\",\"complete\":true,\"review_only\":true,\"pages\":"<<count
            <<",\"source_sha256\":\""<<before.sha256<<"\",\"color_managed\":false,\"sample_domain\":\""<<(codec==13?"wic_jxr_decoded_native_codes":codec==6?"psd_merged_native":codec==4?"rgbe_stored_linear_midpoint":codec==3?"pfm_scaled_float64":codec==2?"native_dng_cfa_blocks":"native_tiff")<<"\"}\n";
        return 0;
    }
    if(args.size()==7&&args[0]=="image-sequence-compare-appcontainer"){
        namespace seq=media::sequence;
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto left=seq::observe_sequence(args[1],args[5],args[2],expected);
        const auto right=seq::observe_sequence(args[1],args[6],args[2],expected);
        const auto match=seq::compare_sequences(left,right);
        std::cout<<std::setprecision(17)
            <<"{\"schema\":1,\"complete\":true,\"review_only\":true,\"comparable\":"<<(match.comparable?"true":"false")
            <<",\"exact_decoded_frames\":"<<(match.exact_decoded_frames?"true":"false")
            <<",\"same_repeat_model\":"<<(match.same_repeat_model?"true":"false")
            <<",\"visual_similarity\":"<<match.visual_similarity<<",\"duration_similarity\":"<<match.duration_similarity
            <<",\"coverage\":"<<match.coverage<<",\"left_frames\":"<<left.frames.size()
            <<",\"right_frames\":"<<right.frames.size()<<",\"left_sha256\":\""<<left.source_sha256
            <<"\",\"right_sha256\":\""<<right.source_sha256<<"\",\"color_managed\":false}\n";
        return 0;
    }
    if(args.size()==6&&args[0]=="image-sequence-analysis-jsonl-appcontainer"){
        namespace seq=media::sequence;
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto observation=seq::observe_sequence(args[1],args[5],args[2],expected);
        const auto quality=[](const media::PixelQuality& q){
            std::cout<<"{\"mean_luma\":"<<q.mean_luma<<",\"luma_stddev\":"<<q.luma_stddev
                <<",\"laplacian_energy\":"<<q.laplacian_energy<<",\"edge_energy\":"<<q.edge_energy
                <<",\"flat_noise\":"<<q.flat_noise<<",\"clipped_fraction\":"<<q.clipped_fraction
                <<",\"block_ratio\":"<<q.block_ratio<<",\"blur\":"<<q.perceptual.blur
                <<",\"blur_support\":"<<q.perceptual.blur_support<<",\"noise_mad\":"<<q.perceptual.noise_mad
                <<",\"weak_grid\":"<<q.perceptual.weak_grid<<",\"ringing\":"<<q.perceptual.ringing<<"}";
        };
        std::cout<<std::setprecision(17);
        for(std::size_t i=0;i<observation.frames.size();++i){
            const auto& f=observation.frames[i];
            std::cout<<"{\"schema\":1,\"kind\":\"frame\",\"index\":"<<i<<",\"width\":"<<f.width
                <<",\"height\":"<<f.height<<",\"rgba16le_sha256\":\""<<f.rgba_sha256
                <<"\",\"mean_alpha\":"<<f.mean_alpha<<",\"transparent_fraction\":"<<f.transparent_fraction
                <<",\"duration\":";
            if(observation.summary.kind==seq::Kind::pages)std::cout<<"null";
            else std::cout<<"{\"numerator\":"<<f.duration.numerator<<",\"denominator\":"<<f.duration.denominator<<"}";
            std::cout<<",\"black_background\":";quality(f.black_background);
            std::cout<<",\"white_background\":";quality(f.white_background);
            std::cout<<"}\n";
        }
        std::cout<<"{\"schema\":1,\"kind\":\"footer\",\"complete\":true,\"review_only\":true"
            <<",\"frames\":"<<observation.frames.size()<<",\"source_sha256\":\""<<observation.source_sha256
            <<"\",\"color_managed\":false,\"quality_domain\":\"rgba16_sample_space\"}\n";
        return 0;
    }
    if(args.size()==6&&args[0]=="image-sequence-jsonl-appcontainer"){
        namespace seq=media::sequence;
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const media::WorkerLimits limits{256*1024*1024,120000,media::WorkerIsolation::app_container};
        const auto before=media::fingerprint(args[5]);
        media::FileReader reader(args[5]);
        if(reader.identity()!=before.identity||!before.identity.size||before.identity.size>media::bmp_ipc_limit)
            throw std::runtime_error("Sequence source identity or size exceeds policy");
        std::vector<std::byte> input(static_cast<std::size_t>(before.identity.size));
        std::size_t offset=0;
        while(offset<input.size()){
            const auto count=reader.read(std::span<std::byte>(input).subspan(offset));
            if(!count||count>input.size()-offset)throw std::runtime_error("Incomplete sequence source read");
            offset+=count;
        }
        std::array<std::byte,1> extra{};
        if(reader.read(extra)||reader.identity()!=before.identity||media::sha256_bytes(input)!=before.sha256)
            throw std::runtime_error("Sequence source changed during read");
        std::vector<std::string> records;
        const auto kind=[](seq::Kind k){return k==seq::Kind::animation?"animation":"page";};
        const auto summary=seq::visit_in_worker(args[2],expected,layout.root,input,[&](const seq::PageView& page){
            std::vector<std::byte> pixels(page.rgba16le.begin(),page.rgba16le.end());
            const auto digest=media::sha256_bytes(pixels);
            const auto& f=page.control;
            std::ostringstream row;
            row<<"{\"schema\":1,\"kind\":\""<<kind(page.kind)<<"\",\"index\":"<<page.index
               <<",\"width\":"<<page.width<<",\"height\":"<<page.height
               <<",\"duration\":";
            if(page.kind==seq::Kind::pages)row<<"null";
            else row<<"{\"numerator\":"<<f.duration.numerator<<",\"denominator\":"<<f.duration.denominator<<"}";
            row<<",\"source_rect\":{\"x\":"<<f.rect.x<<",\"y\":"<<f.rect.y
               <<",\"width\":"<<f.rect.width<<",\"height\":"<<f.rect.height<<"}"
               <<",\"blend\":\""<<(f.blend==seq::Blend::source?"source":"over")<<"\""
               <<",\"disposal\":\""<<(f.disposal==seq::Disposal::keep?"keep":
                    f.disposal==seq::Disposal::background?"background":"previous")<<"\""
               <<",\"rgba16le_sha256\":\""<<digest<<"\",\"bytes\":"<<pixels.size()<<"}";
            records.push_back(row.str());
        },media::bmp_ipc_limit,limits);
        if(reader.identity()!=before.identity||!media::audit_unchanged(args[5],before)||
           records.size()!=summary.frames)
            throw std::runtime_error("Sequence evidence incomplete or source changed");
        const auto codec=[](seq::Codec c){
            switch(c){
                case seq::Codec::gif:return "GIF";
                case seq::Codec::apng:return "APNG";
                case seq::Codec::webp:return "WebP";
                case seq::Codec::tiff:return "TIFF";
                case seq::Codec::jxl:return "JPEG XL";
                case seq::Codec::heif:return "HEIF";
            }
            throw std::runtime_error("Unknown sequence codec");
        };
        const auto repeat=[](seq::Repeat r){
            switch(r){
                case seq::Repeat::unspecified:return "unspecified";
                case seq::Repeat::gif_repeats:return "gif_repeats";
                case seq::Repeat::total_plays:return "total_plays";
                case seq::Repeat::webp_loop:return "webp_loop";
            }
            throw std::runtime_error("Unknown sequence repeat model");
        };
        for(const auto& record:records)std::cout<<record<<'\n';
        std::cout<<"{\"schema\":1,\"kind\":\"footer\",\"complete\":true,\"review_only\":true"
                 <<",\"codec\":\""<<codec(summary.codec)<<"\",\"sequence_kind\":\""<<kind(summary.kind)
                 <<"\",\"frames\":"<<summary.frames<<",\"width\":"<<summary.width<<",\"height\":"<<summary.height
                 <<",\"repeat_model\":\""<<repeat(summary.repeat)<<"\",\"repeat_count\":"<<summary.repeat_count
                 <<",\"background_argb\":"<<summary.background_argb<<",\"flags\":"<<summary.flags
                 <<",\"source_sha256\":\""<<before.sha256<<"\",\"encoding\":\"straight_rgba16le_projection\""
                 <<",\"color_managed\":false}\n";
        std::cout.flush();
        if(!std::cout)throw std::runtime_error("Sequence output incomplete");
        return 0;
    }
    if(args.size()==6&&(args[0]=="image-rgb-appcontainer"||args[0]=="image-color-managed-rgb-appcontainer")){
        const bool managed=args[0]=="image-color-managed-rgb-appcontainer";
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto limits=media::large_image_limits();
        const auto before=media::fingerprint(args[5]);
        std::vector<std::byte> rgb;unsigned w{},h{};std::string domain;
        media::visit_image_pixels(layout.root,args[5],args[2],expected,
            [&](media::RgbView image,const std::string& sha,const std::string&){
                if(sha!=before.sha256||!rgb.empty())throw std::runtime_error("RGB source identity or multiple callbacks");
                w=image.width;h=image.height;domain=image.sample_domain;
                const auto pixels=static_cast<std::uint64_t>(w)*h;
                if(!media::valid_analysis_geometry(w,h)||image.pixels.size()!=pixels*3)
                    throw std::runtime_error("RGB export geometry budget");
                rgb.assign(image.pixels.begin(),image.pixels.end());
            },{},limits,managed);
        if(rgb.empty()||media::FileReader(args[5]).identity()!=before.identity)
            throw std::runtime_error("RGB export incomplete or source changed");
#ifdef _WIN32
        if(_setmode(_fileno(stdout),_O_BINARY)==-1)throw std::runtime_error("Binary stdout unavailable");
#endif
        std::cout<<"{\"schema\":1,\"width\":"<<w<<",\"height\":"<<h<<",\"bytes\":"<<rgb.size()<<",\"source_sha256\":";
        json_string(before.sha256);
        const auto encoding=managed?(domain.starts_with("icc_")?std::string("icc_managed_srgb8_white"):domain):domain.ends_with("rgb8")?domain:std::string("rgb8");
        std::cout<<",\"encoding\":\""<<encoding<<"\",\"transport\":\"rgb8\",\"sample_domain\":";
        json_string(domain);std::cout<<",\"review_only\":true}\n";
        std::cout.write(reinterpret_cast<const char*>(rgb.data()),static_cast<std::streamsize>(rgb.size()));
        std::cout.flush();
        if(!std::cout)throw std::runtime_error("RGB output incomplete");
        return 0;
    }
    if(args.size()==6&&args[0]=="image-thumbnail-stream-appcontainer"){
        // Browser-only projection of authenticated typed blocks. No full
        // resolution RGB raster, float raster, embedding or feature cache.
        const auto* format=media::image_format_for_path(args[5]);
        if(!format)throw std::invalid_argument("Unknown thumbnail format");
        const auto route=media::image_route(format->extension,media::professional_raw_available);
        const auto plan=media::image_color_plan(format->extension,media::professional_raw_available,media::ImageColorIntent::review);
        if(!plan.available||(route.still!=media::ImageRoute::typed&&route.still!=media::ImageRoute::scanlines))
            throw std::invalid_argument("Streamed thumbnail requires a typed still image");
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto before=media::fingerprint(args[5]);
        struct Cell {std::array<std::uint64_t,3> sum{};std::uint64_t count{};};
        std::vector<Cell> cells;
        unsigned width{},height{},w{},h{};
        auto color_domain=media::native_tiff::ColorDomain::native;
        const auto pages=media::native_tiff::visit_in_worker(args[2],expected,layout.temporary,args[5],
            [&](const media::native_tiff::BlockView& block){
                const auto& page=block.page;
                const auto [pw,ph]=media::projected_dimensions(page);
                if(page.index||!media::valid_analysis_geometry(pw,ph))
                    throw std::runtime_error("Invalid thumbnail page geometry");
                if(cells.empty()){
                    width=pw;height=ph;color_domain=page.color_domain;
                    const auto largest=std::max(width,height);
                    w=std::max(1u,std::min(width,192u*width/largest));
                    h=std::max(1u,std::min(height,192u*height/largest));
                    cells.resize(static_cast<std::size_t>(w)*h);
                    if(plan.managed_transport&&color_domain==media::native_tiff::ColorDomain::native&&
                        !(route.typed_codec==14&&page.sample_format==3))
                        throw std::runtime_error("Managed thumbnail sample domain unavailable");
                    if(!plan.managed_transport&&color_domain!=media::native_tiff::ColorDomain::native)
                        throw std::runtime_error("Unexpected thumbnail color domain");
                }
                if(pw!=width||ph!=height||page.color_domain!=color_domain)
                    throw std::runtime_error("Thumbnail page geometry or color changed");
                media::visit_typed_colors(block,[&](unsigned x,unsigned y,const std::array<double,3>& rgb){
                    const auto dx=static_cast<unsigned>((static_cast<std::uint64_t>(x+1)*w-1)/width);
                    const auto dy=static_cast<unsigned>((static_cast<std::uint64_t>(y+1)*h-1)/height);
                    auto& cell=cells[static_cast<std::size_t>(dy)*w+dx];
                    for(unsigned c=0;c<3;++c)cell.sum[c]+=std::to_integer<unsigned>(media::review_quantize(rgb[c]));
                    ++cell.count;
                });
            },media::large_image_limits(),{},plan.codec);
        if(pages!=1||cells.empty()||!media::audit_unchanged(args[5],before))
            throw std::runtime_error("Streamed thumbnail incomplete or changed");
        std::vector<std::byte> rgb(cells.size()*3);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
            const auto i=static_cast<std::size_t>(y)*w+x;
            const auto expected_count=static_cast<std::uint64_t>((x+1)*width/w-x*width/w)*((y+1)*height/h-y*height/h);
            if(!expected_count||cells[i].count!=expected_count)throw std::runtime_error("Thumbnail coverage mismatch");
            for(unsigned c=0;c<3;++c)rgb[i*3+c]=static_cast<std::byte>((cells[i].sum[c]+expected_count/2)/expected_count);
        }
        std::cout<<"{\"review_only\":true,\"width\":"<<w<<",\"height\":"<<h
            <<",\"source_sha256\":\""<<before.sha256
            <<"\",\"sample_domain\":\"streamed_display_projection\",\"color_domain\":"<<static_cast<unsigned>(color_domain)
            <<",\"rgb_hex\":\"";
        constexpr char hex[]="0123456789abcdef";
        for(const auto value:rgb){const auto v=std::to_integer<unsigned>(value);std::cout<<hex[v>>4]<<hex[v&15];}
        std::cout<<"\"}\n";return 0;
    }
    if(args.size()==6&&args[0]=="image-thumbnail-appcontainer"){
        auto extension=args[5].extension().u8string();
        for(auto& c:extension)if(c>=u8'A'&&c<=u8'Z')c=static_cast<char8_t>(c-u8'A'+u8'a');
        const bool webp=extension==u8".webp";
        if(!webp&&extension!=u8".jpg"&&extension!=u8".jpeg"&&extension!=u8".jpe"&&extension!=u8".jfif"&&
            extension!=u8".png"&&extension!=u8".bmp"&&extension!=u8".tif"&&extension!=u8".tiff"&&
            extension!=u8".jxr"&&extension!=u8".wdp"&&extension!=u8".hdp")
            throw std::invalid_argument("Scaled thumbnail codec unavailable");
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto before=media::fingerprint(args[5]);
        std::vector<std::byte> rgb;unsigned w{},h{};
        const auto pages=media::native_tiff::visit_in_worker(args[2],expected,layout.temporary,args[5],
            [&](const media::native_tiff::BlockView& block){
                const auto& p=block.page;const auto& r=block.region;
                if(p.index||p.width<1||p.height<1||p.width>192||p.height>192||
                    p.channels!=3||p.bits!=8||p.sample_format!=1||p.photometric!=2||p.orientation!=1||
                    p.extra_count||p.color_domain!=media::native_tiff::ColorDomain::native||
                    r.x||r.width!=p.width||static_cast<std::size_t>(r.y)*p.width*3!=rgb.size())
                    throw std::runtime_error("Scaled thumbnail evidence geometry");
                if(!w){w=p.width;h=p.height;}
                if(w!=p.width||h!=p.height)throw std::runtime_error("Scaled thumbnail geometry changed");
                rgb.insert(rgb.end(),block.samples.begin(),block.samples.end());
            },{256*1024*1024,12000,media::WorkerIsolation::app_container},{},
            webp?media::native_tiff::scaled_webp_codec:media::native_tiff::scaled_wic_codec);
        if(pages!=1||!w||!h||rgb.size()!=static_cast<std::size_t>(w)*h*3||
            !media::audit_unchanged(args[5],before))throw std::runtime_error("Scaled thumbnail incomplete");
        std::cout<<"{\"review_only\":true,\"width\":"<<w<<",\"height\":"<<h
            <<",\"source_sha256\":\""<<before.sha256
            <<"\",\"sample_domain\":\"scaled_assumed_srgb_display\",\"rgb_hex\":\"";
        constexpr char hex[]="0123456789abcdef";
        for(const auto value:rgb){const auto v=std::to_integer<unsigned>(value);std::cout<<hex[v>>4]<<hex[v&15];}
        std::cout<<"\"}\n";return 0;
    }
    if(args.size()==6&&(args[0]=="image-preview-appcontainer"||args[0]=="video-preview-appcontainer")){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto limits=args[0].string().starts_with("image-")?media::large_image_limits():media::WorkerLimits{256*1024*1024,120000,media::WorkerIsolation::app_container};
        const auto before=media::fingerprint(args[5]);
        std::vector<std::byte> rgb;unsigned w{},h{};std::string preview_domain;
        if(args[0]=="image-preview-appcontainer"){
            media::visit_image_pixels(layout.root,args[5],args[2],expected,
                [&](media::RgbView image,const std::string& sha,const std::string&){
                    if(sha!=before.sha256)throw std::runtime_error("Preview source changed");
                    preview_domain=image.sample_domain;
                    const auto largest=std::max(image.width,image.height);
                    w=std::max(1u,std::min(image.width,192u*image.width/largest));
                    h=std::max(1u,std::min(image.height,192u*image.height/largest));
                    rgb.resize(static_cast<std::size_t>(w)*h*3);
                    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
                        const auto x0=x*image.width/w,x1=(x+1)*image.width/w;
                        const auto y0=y*image.height/h,y1=(y+1)*image.height/h;
                        std::array<std::uint64_t,3> sums{};
                        for(auto yy=y0;yy<y1;++yy)for(auto xx=x0;xx<x1;++xx)
                            for(unsigned c=0;c<3;++c)sums[c]+=std::to_integer<unsigned>(image.pixels[(static_cast<std::size_t>(yy)*image.width+xx)*3+c]);
                        const auto n=static_cast<std::uint64_t>(x1-x0)*(y1-y0);
                        for(unsigned c=0;c<3;++c)rgb[(static_cast<std::size_t>(y)*w+x)*3+c]=static_cast<std::byte>((sums[c]+n/2)/n);
                    }
                },{},limits,false,true);
        }else{
            // A one-page preview does not claim complete video coverage.
            const auto page=media::observe_video_page(args[2],expected,layout.temporary,args[5],1000,0,1,limits);
            if(page.identity!=before.identity)throw std::runtime_error("Preview video changed");
            w=h=media::detail_side;
            rgb.assign(page.samples.front().rgb_detail.begin(),page.samples.front().rgb_detail.end());
        }
        if(media::FileReader(args[5]).identity()!=before.identity)throw std::runtime_error("Preview identity changed");
        std::cout<<"{\"review_only\":true,\"width\":"<<w<<",\"height\":"<<h<<",\"source_sha256\":";
        json_string(before.sha256);
        if(!preview_domain.empty()){std::cout<<",\"sample_domain\":";json_string(preview_domain);}
        std::cout<<",\"rgb_hex\":\"";
        constexpr char hex[]="0123456789abcdef";
        for(const auto b:rgb){const auto v=std::to_integer<unsigned>(b);std::cout<<hex[v>>4]<<hex[v&15];}
        std::cout<<"\"}\n";return 0;
    }
    if(args.size()==9&&args[0]=="video-contact-page-appcontainer"){
        const auto period=unsigned_value(args[6]),first=unsigned_value(args[7]),count=unsigned_value(args[8]);
        if(period!=1000||count<1||count>12||first>65536-count)
            throw std::invalid_argument("Invalid video contact page request");
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto before=media::fingerprint(args[5]);
        const auto page=media::observe_video_page(args[2],expected,layout.temporary,args[5],
            static_cast<unsigned>(period),static_cast<unsigned>(first),static_cast<unsigned>(count),
            {256*1024*1024,120000,media::WorkerIsolation::app_container});
        if(page.identity!=before.identity||page.samples.empty()||page.samples.size()>count||
            !media::audit_unchanged(args[5],before))
            throw std::runtime_error("Video contact page identity or coverage invalid");
        constexpr char hex[]="0123456789abcdef";
        std::cout<<"{\"review_only\":true,\"period_ms\":1000,\"first\":"<<first
            <<",\"more\":"<<(page.more?"true":"false")<<",\"width\":"<<media::detail_side
            <<",\"height\":"<<media::detail_side<<",\"source_sha256\":";
        json_string(before.sha256);std::cout<<",\"frames\":[";
        for(std::size_t i=0;i<page.samples.size();++i){
            if(i)std::cout<<',';
            std::cout<<"{\"sample\":"<<(first+i)<<",\"time_ms\":"<<page.samples[i].actual_milliseconds
                <<",\"rgb_hex\":\"";
            for(const auto b:page.samples[i].rgb_detail){
                const auto value=std::to_integer<unsigned>(b);
                std::cout<<hex[value>>4]<<hex[value&15];
            }
            std::cout<<"\"}";
        }
        std::cout<<"]}\n";return 0;
    }
    if(args.size()==7&&args[0]=="image-reference-quality-appcontainer"){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto limits=media::large_image_limits();
        const auto left=media::fingerprint(args[5]),right=media::fingerprint(args[6]);
        unsigned w{},h{};std::vector<double> a,b;std::string left_domain,right_domain;
        media::visit_image_pixels(layout.root,args[5],args[2],expected,
            [&](media::RgbView image,const std::string& sha,const std::string&){
                if(sha!=left.sha256)throw std::runtime_error("Reference content changed");
                w=image.width;h=image.height;left_domain=image.sample_domain;a=media::reference_luma64(image);
            },{},limits,false,true);
        media::visit_image_pixels(layout.root,args[6],args[2],expected,
            [&](media::RgbView image,const std::string& sha,const std::string&){
                if(sha!=right.sha256||image.width!=w||image.height!=h)
                    throw std::runtime_error("Reference identity or geometry mismatch");
                right_domain=image.sample_domain;b=media::reference_luma64(image);
            },{},limits,false,true);
        const auto q=media::compare_luma_quality64(a,b,w,h);
        if(media::FileReader(args[5]).identity()!=left.identity||media::FileReader(args[6]).identity()!=right.identity)
            throw std::runtime_error("Reference identity changed");
        std::cout<<std::setprecision(17)<<"{\"review_only\":true,\"complete\":true,\"mutation_authorized\":false,\"source_sha256\":\""<<left.sha256<<"\",\"right_sha256\":\""<<right.sha256<<"\",\"scope\":\"registered_full_resolution_luma\","
            <<"\"left_sample_domain\":\""<<left_domain<<"\",\"right_sample_domain\":\""<<right_domain<<"\","
            <<"\"width\":"<<w<<",\"height\":"<<h<<",\"mse\":"<<q.mse<<",\"ssim\":"<<q.ssim
            <<",\"gms_mean\":"<<q.gms_mean<<",\"gmsd_valid_interior\":"<<q.gmsd<<",\"psnr_db\":";
        if(q.psnr_db)std::cout<<*q.psnr_db;else std::cout<<"null";
        std::cout<<",\"ms_ssim\":";
        if(q.ms_ssim)std::cout<<*q.ms_ssim;else std::cout<<"null";
        std::cout<<",\"ssim_windows\":"<<q.ssim_windows<<",\"gradient_windows\":"<<q.gradient_windows
            <<",\"identical_luma\":"<<(q.mse==0?"true":"false")<<"}\n";return 0;
    }
    if(args.size()==6&&(args[0]=="dashboard-image-signature-appcontainer"||args[0]=="dashboard-video-signature-appcontainer"||args[0]=="dashboard-audio-signature-appcontainer")){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto before=media::fingerprint(args[5]);
        const media::WorkerLimits limits{256*1024*1024,120000,media::WorkerIsolation::app_container};
        std::ostringstream evidence;evidence<<std::setprecision(17);
        if(args[0]=="dashboard-image-signature-appcontainer"){
            const auto observation=media::observe_image(args[1],args[5],args[2],expected,{},media::large_image_limits());
            if(observation.source_sha256!=before.sha256)throw std::runtime_error("Image signature identity changed");
            evidence<<"\"means\":[";
            bool first=true;for(const auto& region:observation.signature.regions){
                if(!first)evidence<<',';first=false;
                std::array<double,3> mean{};
                for(std::size_t i=0;i<region.values.size();++i)mean[i%3]+=region.values[i];
                constexpr auto n=media::visual_grid_side*media::visual_grid_side;
                evidence<<'['<<mean[0]/n<<','<<mean[1]/n<<','<<mean[2]/n<<']';
            }
            evidence<<']';
        }else if(args[0]=="dashboard-video-signature-appcontainer"){
            const auto observation=media::observe_video(args[2],expected,layout.temporary,args[5],1000,limits);
            if(observation.identity!=before.identity)throw std::runtime_error("Video signature identity changed");
            evidence<<"\"count\":"<<observation.samples.size();
        }else{
            const auto observation=media::observe_audio(args[2],expected,layout.temporary,args[5],limits);
            if(observation.identity!=before.identity)throw std::runtime_error("Audio signature identity changed");
            evidence<<"\"count\":"<<observation.frames.size();
        }
        if(!media::audit_unchanged(args[5],before))throw std::runtime_error("Signature source changed");
        std::cout<<"{\"schema\":1,\"review_only\":true,\"mutation_authorized\":false,\"source_sha256\":\""<<before.sha256<<"\","<<evidence.str()<<"}\n";
        return 0;
    }
    if(args.size()==6&&args[0]=="av-audit-appcontainer"){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto before=media::fingerprint(args[5]);
        const auto audit=media::observe_av_audit(args[2],expected,layout.temporary,args[5],
            {256*1024*1024,180000,media::WorkerIsolation::app_container});
        if(audit.identity!=before.identity||!media::audit_unchanged(args[5],before))throw std::runtime_error("AV audit source changed");
        std::cout<<"{\"schema\":1,\"review_only\":true,\"mutation_authorized\":false,\"source_sha256\":\""<<before.sha256
            <<"\",\"packet_walk_complete\":true,\"streams\":[";
        bool first=true;for(const auto& s:audit.streams){
            if(!first)std::cout<<',';first=false;
            std::cout<<"{\"type\":"<<static_cast<unsigned>(s.type)<<",\"codec\":";json_string(media::source_codec_name(s.codec));
            std::cout<<",\"tags\":"<<static_cast<unsigned>(s.tags)<<",\"transfer\":"<<static_cast<unsigned>(s.transfer)
                <<",\"status\":"<<static_cast<unsigned>(s.status)<<",\"bits\":"<<s.bit_depth<<",\"packets\":"<<s.packets
                <<",\"frames\":"<<s.frames<<",\"width\":"<<s.width<<",\"height\":"<<s.height<<",\"rate\":"<<s.rate<<",\"channels\":"<<s.channels<<'}';
        }
        std::cout<<"]}\n";return 0;
    }
    if(args.size()==6&&(args[0]=="image-quality-appcontainer"||args[0]=="video-quality-appcontainer"||
        args[0]=="video-quality-with-audio-appcontainer"||args[0]=="video-quality-dense-appcontainer"||
        args[0]=="video-quality-all-frames-appcontainer"||args[0]=="video-quality-all-frames-stream-appcontainer"||args[0]=="audio-quality-appcontainer")){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const auto limits=args[0].string().starts_with("image-")?media::large_image_limits():media::WorkerLimits{256*1024*1024,120000,media::WorkerIsolation::app_container};
        std::cout<<std::setprecision(17);
        const auto print_perceptual=[](const media::PerceptualDiagnostics& p){
            std::cout<<"{\"blur_reblur\":"<<p.blur<<",\"blur_support\":"<<p.blur_support
                <<",\"haar_noise_mad\":"<<p.noise_mad<<",\"weak_grid\":"<<p.weak_grid
                <<",\"grid_support\":"<<p.grid_support<<",\"ringing_proxy\":"<<p.ringing
                <<",\"noise_samples\":"<<p.noise_samples<<'}';
        };
        const auto print_quality=[&](const media::PixelQuality& q){
            std::cout<<"{\"mean_luma\":"<<q.mean_luma<<",\"luma_stddev\":"<<q.luma_stddev
                <<",\"laplacian_energy\":"<<q.laplacian_energy<<",\"edge_energy\":"<<q.edge_energy
                <<",\"flat_noise_proxy\":"<<q.flat_noise<<",\"block_ratio_proxy\":"<<q.block_ratio
                <<",\"block_excess_normalized\":"<<media::normalized_block_excess(q.block_ratio)
                <<",\"clipped_fraction\":"<<q.clipped_fraction<<",\"noise_samples\":"<<q.noise_samples
                <<",\"block_samples\":"<<q.block_samples<<",\"sampled_pixels\":"<<q.pixels<<",\"perceptual\":";
            print_perceptual(q.perceptual);std::cout<<'}';
        };
        const auto print_pyramid=[](const media::QualityPyramid& pyramid,unsigned width,unsigned height,double frames){
            std::cout<<'[';
            for(unsigned k=0;k<2;++k){
                if(k)std::cout<<',';
                const auto factor=2u<<k;
                const auto& p=pyramid[k];
                std::cout<<"{\"factor\":"<<factor<<",\"width\":"<<(width+factor-1)/factor
                    <<",\"height\":"<<(height+factor-1)/factor<<",\"blur\":"<<p.blur/frames
                    <<",\"blur_support\":"<<p.blur_support/frames<<",\"noise\":"<<p.noise/frames
                    <<",\"weak_grid\":"<<p.weak_grid/frames<<",\"ringing\":"<<p.ringing/frames
                    <<",\"edge\":"<<p.edge/frames<<",\"noise_samples\":"<<p.noise_samples<<'}';
            }
            std::cout<<']';
        };
        const auto print_nss=[](const media::NaturalStatistics& x){
            std::cout<<"[";
            for(std::size_t k=0;k<x.values.size();++k){if(k)std::cout<<',';std::cout<<x.values[k];}
            std::cout<<']';
        };
        const auto print_audio=[](const media::AudioQuality& q){
            std::cout<<"{\"decoded_seconds\":"<<q.seconds<<",\"informative_fraction\":"<<q.informative_fraction
                <<",\"rate\":"<<q.rate<<",\"channels\":"<<q.channels<<",\"pcm_rms\":"<<q.rms
                <<",\"pcm_peak\":"<<q.peak<<",\"pcm_clipped_fraction\":"<<q.clipped_fraction<<'}';
        };
        if(args[0]=="image-quality-appcontainer"){
            if(media::is_exr_source(args[5])){
                struct Visual {unsigned part,w,h;media::PixelQuality quality;std::string domain;};
                std::vector<Visual> projections;
                const auto report=media::observe_exr_structure(layout.root,args[5],args[2],expected,
                    [&](unsigned part,media::RgbView view){
                        projections.push_back({part,view.width,view.height,media::analyze_pixels(view),std::string(view.sample_domain)});
                    },{},limits);
                std::cout<<std::setprecision(17)<<"{\"schema\":1,\"review_only\":true,\"complete\":true,\"mutation_authorized\":false"
                    <<",\"quality_scope\":\"all_exr_parts_levels_channels\",\"sample_domain\":\"native_exr_structured\""
                    <<",\"source_sha256\":\""<<report.source_sha256<<"\",\"native_layout_sha256\":\""<<report.native_layout_sha256
                    <<"\",\"color_managed\":false,\"chunks\":"<<report.summary.chunks<<",\"records\":"<<report.summary.records<<",\"parts\":[";
                for(std::size_t i=0;i<report.parts.size();++i){
                    if(i)std::cout<<',';
                    const auto& p=report.parts[i];
                    std::cout<<"{\"part\":"<<p.part<<",\"storage\":"<<p.storage<<",\"projected\":"<<(p.projected?"true":"false")<<",\"projection_reason\":";
                    json_string(p.projection_reason);std::cout<<",\"chromaticities\":";
                    if(p.has_chromaticities){std::cout<<'[';for(unsigned k=0;k<8;++k){if(k)std::cout<<',';std::cout<<p.chromaticities[k];}std::cout<<']';}else std::cout<<"null";
                    std::cout<<'}';
                }
                std::cout<<"],\"channels\":[";bool first=true;
                for(const auto& [key,s]:report.channels){
                    if(!first)std::cout<<',';
                    first=false;
                    std::cout<<"{\"part\":"<<key.part<<",\"level_x\":"<<key.level_x<<",\"level_y\":"<<key.level_y
                        <<",\"channel\":"<<key.channel<<",\"name_hex\":\"";
                    constexpr char hex[]="0123456789abcdef";
                    for(char ch:s.name){const auto v=static_cast<unsigned char>(ch);std::cout<<hex[v>>4]<<hex[v&15u];}
                    std::cout<<"\",\"sample_type\":"<<s.type<<",\"storage\":"<<s.storage<<",\"samples\":"<<s.samples
                        <<",\"native_bytes\":"<<s.bytes<<",\"blocks\":"<<s.blocks<<",\"x_sampling\":"<<s.x_sampling<<",\"y_sampling\":"<<s.y_sampling
                        <<",\"finite\":"<<s.finite<<",\"nan\":"<<s.nan<<",\"positive_infinity\":"<<s.positive_infinity
                        <<",\"negative_infinity\":"<<s.negative_infinity<<",\"min\":"<<s.minimum<<",\"max\":"<<s.maximum
                        <<",\"mean\":"<<s.mean<<",\"variance\":"<<s.variance()<<'}';
                }
                std::cout<<"],\"visual_projections\":[";
                for(std::size_t i=0;i<projections.size();++i){
                    if(i)std::cout<<',';
                    const auto& p=projections[i];
                    std::cout<<"{\"part\":"<<p.part<<",\"width\":"<<p.w<<",\"height\":"<<p.h<<",\"quality_precision\":\"float64_prequantization_review\",\"sample_domain\":";
                    json_string(p.domain);std::cout<<",\"quality\":";print_quality(p.quality);std::cout<<'}';
                }
                std::cout<<"]}\n";return 0;
            }
            // Native evidence is independent of the display/model RGB8 projection.
            // Never substitute projected samples for a failed native observation.
            namespace tiff=media::native_tiff;
            const auto* format=media::image_format_for_path(args[5]);
            const auto route=format?media::image_route(format->extension,media::professional_raw_available):media::ImageRoutePlan{};
            const bool jxr=format&&(format->extension==u8".jxr"||format->extension==u8".wdp"||format->extension==u8".hdp");
            const bool raw=format&&media::professional_raw_available&&media::professional_raw_extension(format->extension);
            const bool typed=route.still==media::ImageRoute::typed||jxr;
            std::vector<tiff::PageStatistics> native_pages;
            std::string native_sha,native_domain,native_failure;
            if(typed||raw){
                const auto before=media::fingerprint(args[5]);
                native_sha=before.sha256;
                std::unique_ptr<tiff::StatisticsBuilder> current;
                try{
                    if(raw){
                        native_domain="native_raw_sensor_single_plane";
                        const auto metadata=media::native_raw::visit_in_worker(args[2],expected,layout.temporary,args[5],
                            [&](const media::native_raw::Metadata& m,const media::native_raw::Block& b){
                                const tiff::Page page{0,m.width,m.height,1,m.bits,m.format,1,1,true,{},0};
                                if(!current)current=std::make_unique<tiff::StatisticsBuilder>(page);
                                current->append({page,{0,b.first_row,m.width,b.rows},b.samples});
                            },limits);
                        if(!current||!metadata.width||!metadata.height)throw std::runtime_error("Missing RAW native coverage");
                        native_pages.push_back(current->finish());
                    }else{
                        const auto codec=jxr?13u:route.typed_codec;
                        native_domain=codec==13?"wic_jxr_decoded_native_codes":codec==6?"psd_merged_native":
                            codec==4?"rgbe_stored_linear_midpoint":codec==3?"pfm_scaled_float64":codec==14?"sdk_decoded_rgba_sample_space":codec==16?"wic_png_decoded_codes":codec==21?"extended_decoded_rgba16_projection":"native_tiff";
                        const auto count=tiff::visit_in_worker(args[2],expected,layout.temporary,args[5],
                            [&](const tiff::BlockView& block){
                                if(!current||block.page.index!=native_pages.size()){
                                    if(current)native_pages.push_back(current->finish());
                                    if(block.page.index!=native_pages.size())throw std::runtime_error("Native quality page order");
                                    current=std::make_unique<tiff::StatisticsBuilder>(block.page);
                                }
                                current->append(block);
                            },limits,{},codec);
                        if(current)native_pages.push_back(current->finish());
                        if(native_pages.size()!=count||!count)throw std::runtime_error("Incomplete native quality page coverage");
                    }
                }catch(const std::bad_alloc&){throw;}
                catch(const media::Cancelled&){throw;}
                catch(const std::exception& e){
                    native_pages.clear();native_failure=e.what();
                }
                if(!media::audit_unchanged(args[5],before))
                    throw std::runtime_error("Source changed during native quality observation");
            }else native_failure="No native typed quality route selected";
            const auto print_native=[&]{
                std::cout<<",\"native_precision\":{\"complete\":"<<(!native_pages.empty()?"true":"false")
                    <<",\"status\":\""<<(!native_pages.empty()?"complete":typed||raw?"unavailable":"not_applicable")<<"\""
                    <<",\"sample_domain\":";
                if(native_pages.empty())std::cout<<"null";else json_string(native_domain);
                std::cout<<",\"reason\":";
                if(native_pages.empty())json_string(native_failure);else std::cout<<"null";
                std::cout<<",\"pages\":[";
                for(std::size_t i=0;i<native_pages.size();++i){
                    if(i)std::cout<<',';
                    const auto& stats=native_pages[i];const auto& p=stats.page;
                    std::cout<<"{\"index\":"<<p.index<<",\"width\":"<<p.width<<",\"height\":"<<p.height
                        <<",\"bits\":"<<p.bits<<",\"sample_format\":"<<p.sample_format<<",\"channels\":"<<p.channels
                        <<",\"orientation\":"<<p.orientation<<",\"photometric\":"<<p.photometric
                        <<",\"pixels\":"<<stats.pixels<<",\"native_bytes\":"<<stats.bytes<<",\"statistics\":[";
                    for(unsigned c=0;c<p.channels;++c){
                        if(c)std::cout<<',';
                        const auto& q=stats.channel[c];
                        std::cout<<"{\"finite\":"<<q.finite<<",\"nonfinite\":"<<q.nonfinite
                            <<",\"nan\":"<<q.nan<<",\"positive_infinity\":"<<q.positive_infinity
                            <<",\"negative_infinity\":"<<q.negative_infinity;
                        if(q.finite)std::cout<<",\"min\":"<<q.minimum<<",\"max\":"<<q.maximum
                            <<",\"mean\":"<<q.mean<<",\"variance\":"<<q.variance;
                        else std::cout<<",\"min\":null,\"max\":null,\"mean\":null,\"variance\":null";
                        std::cout<<",\"horizontal_mad\":"<<q.horizontal_mean_absolute_difference
                            <<",\"vertical_mad\":"<<q.vertical_mean_absolute_difference
                            <<",\"horizontal_pairs\":"<<q.horizontal_pairs<<",\"vertical_pairs\":"<<q.vertical_pairs<<'}';
                    }
                    std::cout<<"]}";
                }
                std::cout<<"]}";
            };
            media::PixelQuality quality;media::NaturalStatistics nss;media::QualityPyramid pyramid{};
            unsigned w{},h{};std::string domain,source_sha;bool prequantization=false;media::AlphaEvidence alpha;
            std::optional<media::sequence::SequenceObservation> sequence;
            try{
            sequence=media::visit_review_frames(layout.root,args[5],args[2],expected,
                [&](media::RgbView image,std::size_t index,const std::string& sha){
                    source_sha=sha;
                    // The sequence branch already computes full-resolution
                    // native RGBA16 diagnostics for each displayed page.
                    if(image.sample_domain=="rgba16_white_review_rgb8")return;
                    if(index)throw std::runtime_error("Unexpected still frame index");
                    w=image.width;h=image.height;domain=image.sample_domain;prequantization=!image.precise_rgb.empty();alpha=image.alpha;
                    quality=media::analyze_pixels(image);
                    pyramid=media::analyze_image_pyramid(image);
                    nss=media::natural_statistics(media::describe_detail(image));
                },{},limits);
            }catch(const std::bad_alloc&){throw;}
            catch(const media::Cancelled&){throw;}
            catch(const std::exception& e){
                if(native_pages.empty())throw;
                if(media::fingerprint(args[5]).sha256!=native_sha)
                    throw std::runtime_error("Source changed before native-only quality report");
                std::cout<<"{\"schema\":2,\"review_only\":true,\"complete\":true,\"mutation_authorized\":false"
                    <<",\"quality_scope\":\"native_samples_only\",\"sample_domain\":";
                json_string(native_domain);
                std::cout<<",\"source_sha256\":\""<<native_sha<<"\",\"visual_projection_complete\":false,\"visual_projection_error\":";
                json_string(e.what());print_native();std::cout<<"}\n";return 0;
            }
            if(!native_sha.empty()&&(sequence?sequence->source_sha256:source_sha)!=native_sha)
                throw std::runtime_error("Native and visual quality source digests differ");
            if(sequence){
                std::cout<<"{\"schema\":1,\"review_only\":true,\"complete\":true,\"mutation_authorized\":false"
                    <<",\"quality_scope\":\"all_sequence_frames\",\"sample_domain\":\"rgba16_color_review\""
                    <<",\"source_sha256\":\""<<sequence->source_sha256<<"\",\"color_policy\":\"per_frame\",\"frames\":[";
                for(std::size_t i=0;i<sequence->frames.size();++i){
                    const auto& f=sequence->frames[i];if(i)std::cout<<',';
                    std::cout<<"{\"index\":"<<i<<",\"width\":"<<f.width<<",\"height\":"<<f.height
                        <<",\"rgba16le_sha256\":\""<<f.rgba_sha256<<"\",\"mean_alpha\":"<<f.mean_alpha
                        <<",\"transparent_fraction\":"<<f.transparent_fraction<<",\"color_domain\":"<<static_cast<unsigned>(f.color)<<",\"duration\":";
                    if(sequence->summary.kind==media::sequence::Kind::pages)std::cout<<"null";
                    else std::cout<<"{\"numerator\":"<<f.duration.numerator<<",\"denominator\":"<<f.duration.denominator<<"}";
                    std::cout<<",\"black_background\":";print_quality(f.black_background);
                    std::cout<<",\"white_background\":";print_quality(f.white_background);std::cout<<'}';
                }
                std::cout<<"]";print_native();std::cout<<"}\n";return 0;
            }
            std::cout<<"{\"review_only\":true,\"mutation_authorized\":false,\"complete\":"<<((typed||raw)&&native_pages.empty()?"false":"true")<<",\"quality_scope\":\"single_full_image\",\"width\":"<<w
                <<",\"height\":"<<h<<",\"source_sha256\":\""<<source_sha<<"\",\"sample_domain\":";
            json_string(domain);
            std::cout<<",\"color_managed\":"<<((domain.starts_with("icc_")||domain.starts_with("nclx_")||domain.starts_with("exif_"))?"true":"false")<<",\"quality\":";
            print_quality(quality);std::cout<<",\"natural_statistics\":";print_nss(nss);
            std::cout<<",\"quality_pyramid\":";print_pyramid(pyramid,w,h,1.);
            std::cout<<",\"alpha_evidence\":";
            if(alpha.pixels)std::cout<<"{\"scope\":\"decoded_alpha_including_implicit_opaque\",\"pixels\":"<<alpha.pixels
                <<",\"transparent\":"<<alpha.transparent<<",\"partial\":"<<alpha.partial<<",\"opaque\":"<<alpha.opaque
                <<",\"mean\":"<<alpha.sum/static_cast<double>(alpha.pixels)<<'}';
            else std::cout<<"null";
            std::cout<<",\"visual_projection_complete\":true,\"quality_precision\":\""<<(prequantization?"float64_prequantization_review":"rgb8_review")<<"\"";print_native();std::cout<<"}\n";return 0;
        }
        if(args[0]=="audio-quality-appcontainer"){
            const auto source=media::fingerprint(args[5]);
            const auto audio=media::observe_audio(args[2],expected,layout.temporary,args[5],limits);
            if(audio.identity!=source.identity||!media::audit_unchanged(args[5],source))throw std::runtime_error("Audio quality source changed");
            std::cout<<"{\"review_only\":true,\"complete\":true,\"mutation_authorized\":false,\"source_sha256\":\""<<source.sha256<<"\",\"audio\":";print_audio(media::analyze_audio(audio));
            std::cout<<",\"source_codec\":";json_string(media::source_codec_name(audio.source_codec));
            std::cout<<",\"source_bit_depth\":"<<audio.source_bit_depth<<",\"source_tags\":"<<static_cast<unsigned>(audio.source_tags);
            std::cout<<",\"mos_features\":";
            if(const auto features=media::audio_mos_features(audio)){
                std::cout<<'[';for(std::size_t i=0;i<features->size();++i){if(i)std::cout<<',';std::cout<<(*features)[i];}std::cout<<']';
            }else std::cout<<"null";
            std::cout<<",\"audio_sample_domain\":\""<<(audio.sample_domain==media::AudioSampleDomain::bounded_float64?"bounded_float64":"unit_normalized_float64")<<"\"";
            const auto& cq=audio.channel_quality;
            std::cout<<",\"channel_quality\":{\"scope\":\"decoded_normalized_pcm_diagnostics_not_subjective_mos\",\"frames\":"<<cq.frames
                <<",\"downmix_rms\":"<<cq.downmix_rms<<",\"cancellation_ratio\":"<<cq.cancellation_ratio<<",\"channels\":[";
            for(unsigned j=0;j<cq.channels;++j){
                if(j)std::cout<<',';
                const auto& ch=cq.channel[j];
                std::cout<<"{\"index\":"<<j<<",\"rms\":"<<ch.rms<<",\"peak\":"<<ch.peak<<",\"dc\":"<<ch.dc
                    <<",\"difference_rms\":"<<ch.difference_rms<<",\"quiet_fraction\":"<<ch.quiet_fraction
                    <<",\"clipped_fraction\":"<<ch.clipped_fraction<<",\"block_rms_min\":"<<ch.block_rms_min
                    <<",\"block_rms_max\":"<<ch.block_rms_max<<",\"crest_factor\":"<<(ch.rms>0?ch.peak/ch.rms:0.)<<'}';
            }
            std::cout<<"],\"correlation\":[";
            for(unsigned j=0;j<cq.channels;++j){
                if(j)std::cout<<',';
                std::cout<<'[';
                for(unsigned k=0;k<cq.channels;++k){if(k)std::cout<<',';std::cout<<cq.correlation[j*media::audio_channel_limit+k];}
                std::cout<<']';
            }
            std::cout<<"]}}\n";return 0;
        }
        double lap{},clipped{},noise{},edge{},block{},block_excess{},luma{},contrast{};
        std::size_t noise_frames{},block_frames{},blur_frames{},robust_noise_frames{};
        media::PerceptualDiagnostics diagnostics;
        std::array<std::array<std::uint64_t,101>,3> quality_hist{};
        unsigned color_profile{};bool have_profile=false;
        auto source_codec=media::SourceCodec::unknown;auto source_tags=media::SourceTagPresence::unknown;
        unsigned transfer_mask{},source_hdr_metadata{},source_depth{};bool have_source_metadata=false,depth_mixed=false;
        media::TemporalAnalyzer temporal;media::NaturalStatistics nss;
        const bool stream_quality=args[0]=="video-quality-all-frames-stream-appcontainer";
        const bool all_frames=stream_quality||args[0]=="video-quality-all-frames-appcontainer";
        const unsigned quality_period=all_frames?media::video_all_frames_period:args[0]=="video-quality-dense-appcontainer"?250u:1000u;
        media::FrameCadenceAnalyzer cadence;
        media::QualityPyramid pyramid{};
        std::optional<media::ImageDetail> cadence_prior;
        unsigned w{},h{};
        std::uint64_t pixels{},last_ms{};
        std::size_t frame_index{};
        const auto source=std::optional<media::Fingerprint>{media::fingerprint(args[5])};
        if(stream_quality)std::cout<<"{\"kind\":\"header\",\"review_only\":true,\"mutation_authorized\":false,\"scope\":\"all_decoded_visible_frames\",\"source_sha256\":\""<<source->sha256<<"\"}\n";
        const auto video=media::stream_video_pages(args[2],expected,layout.temporary,args[5],quality_period,
            media::video_timeline_limit,64,[&](std::span<const media::VideoSample> page){
                for(const auto& sample:page){
                    const auto& q=sample.pixel_quality.value();
                    if(!w){w=sample.frame.grid.width;h=sample.frame.grid.height;}
                    if(w!=sample.frame.grid.width||h!=sample.frame.grid.height)throw std::runtime_error("Video geometry changed");
                    lap+=q.laplacian_energy;clipped+=q.clipped_fraction;edge+=q.edge_energy;
                    luma+=q.mean_luma;contrast+=q.luma_stddev;pixels+=q.pixels;
                    if(q.noise_samples){noise+=q.flat_noise;++noise_frames;}
                    if(q.block_samples){block+=q.block_ratio;block_excess+=media::normalized_block_excess(q.block_ratio);++block_frames;}
                    if(!have_source_metadata){source_codec=sample.source_codec;source_tags=sample.container_tags;source_depth=sample.source_bit_depth;have_source_metadata=true;}
                    if(source_codec!=sample.source_codec||source_tags!=sample.container_tags)throw std::runtime_error("Video source codec or tags changed");
                    transfer_mask|=1u<<static_cast<unsigned>(sample.source_transfer);source_hdr_metadata|=sample.source_hdr_metadata;
                    if(source_depth!=sample.source_bit_depth)depth_mixed=true;
                    if(!have_profile){color_profile=sample.color_profile;have_profile=true;}
                    if(color_profile!=sample.color_profile)throw std::runtime_error("Video color pipeline changed");
                    temporal.append(sample);
                    if(all_frames){
                        cadence.append(sample.actual_milliseconds,cadence_prior?
                            media::compare_detail(*cadence_prior,sample.detail,0).luma_similarity:1.);
                        cadence_prior=sample.detail;
                        for(unsigned k=0;k<2;++k){
                            const auto& src=sample.quality_pyramid.value()[k];
                            auto& dst=pyramid[k];
                            dst.blur+=src.blur;dst.blur_support+=src.blur_support;dst.noise+=src.noise;
                            dst.weak_grid+=src.weak_grid;dst.ringing+=src.ringing;dst.edge+=src.edge;
                            dst.noise_samples+=src.noise_samples;
                        }
                    }
                    const auto statistics=media::natural_statistics(sample.detail);
                    for(std::size_t k=0;k<nss.values.size();++k)nss.values[k]+=statistics.values[k];
                    const auto& p=q.perceptual;
                    const auto bin=[](double v){return static_cast<std::size_t>(std::lround(std::clamp(v,0.,1.)*100));};
                    if(p.blur_support>0)++quality_hist[0][bin(p.blur)];
                    if(p.noise_samples)++quality_hist[1][bin(p.noise_mad)];
                    ++quality_hist[2][bin(p.weak_grid)];
                    if(p.blur_support>0){diagnostics.blur+=p.blur;++blur_frames;}
                    diagnostics.blur_support+=p.blur_support;diagnostics.weak_grid+=p.weak_grid;
                    diagnostics.grid_support+=p.grid_support;diagnostics.ringing+=p.ringing;
                    if(p.noise_samples){diagnostics.noise_mad+=p.noise_mad;++robust_noise_frames;}
                    diagnostics.noise_samples+=p.noise_samples;
                    last_ms=sample.actual_milliseconds;
                    if(stream_quality){
                        std::cout<<"{\"kind\":\"frame\",\"index\":"<<frame_index++
                            <<",\"actual_ms\":"<<sample.actual_milliseconds<<",\"quality\":";
                        print_quality(q);std::cout<<",\"quality_pyramid\":";
                        print_pyramid(sample.quality_pyramid.value(),w,h,1.);std::cout<<"}\n";
                        if(!std::cout)throw std::runtime_error("Frame quality output failed");
                    }
                }
            },limits,{},true);
        std::optional<media::AudioObservation> audio;
        if(args[0]=="video-quality-with-audio-appcontainer"){
            audio=media::observe_audio(args[2],expected,layout.temporary,args[5],limits);
            if(audio->identity!=video.identity)throw std::runtime_error("Media changed between video and audio analysis");
        }
        const auto n=static_cast<double>(video.samples);
        if((stream_quality&&frame_index!=video.samples)||source->identity!=video.identity||!media::audit_unchanged(args[5],*source))
            throw std::runtime_error("Frame quality stream identity mismatch");
        const auto timing=cadence.finish();
        const auto duration=(static_cast<double>(last_ms)+(all_frames?timing.median_interval_ms:quality_period))/1000;
        for(auto& v:nss.values)v/=n;
        diagnostics.blur=blur_frames?diagnostics.blur/static_cast<double>(blur_frames):0.;
        diagnostics.noise_mad=robust_noise_frames?diagnostics.noise_mad/static_cast<double>(robust_noise_frames):0.;
        diagnostics.blur_support/=n;diagnostics.weak_grid/=n;diagnostics.grid_support/=n;diagnostics.ringing/=n;
        const auto p90=[](const auto& hist,std::size_t total){
            if(!total)return 0.;
            std::uint64_t cumulative{};
            for(std::size_t i=0;i<hist.size();++i){cumulative+=hist[i];if(cumulative*10>=9*total)return static_cast<double>(i)/100;}
            return 1.;
        };
        std::cout<<"{";
        if(stream_quality)std::cout<<"\"kind\":\"footer\",";
        std::cout<<"\"complete\":true,\"mutation_authorized\":false,\"source_sha256\":\""<<source->sha256<<"\",";
        std::cout<<"\"review_only\":true,\"sample_count\":"<<video.samples
            <<",\"width\":"<<w<<",\"height\":"<<h
            <<",\"quality_scope\":"<<(all_frames?"\"all_decoded_visible_frames\"":"\"sampled_full_visible_frames\"")<<",\"sampled_pixels\":"<<pixels
            <<",\"laplacian_energy\":"<<lap/n<<",\"edge_energy\":"<<edge/n<<",\"clipped_fraction\":"<<clipped/n
            <<",\"mean_luma\":"<<luma/n<<",\"mean_luma_stddev\":"<<contrast/n
            <<",\"flat_noise_proxy\":"<<(noise_frames?noise/static_cast<double>(noise_frames):0.)
            <<",\"block_ratio_proxy\":"<<(block_frames?block/static_cast<double>(block_frames):0.)
            <<",\"block_excess_normalized\":"<<(block_frames?block_excess/static_cast<double>(block_frames):0.)
            <<",\"container_bitrate_estimate_bps\":"<<(duration>0?8.*static_cast<double>(video.identity.size)/duration:0.)
            <<",\"duration_estimate_seconds\":"<<duration<<",\"perceptual\":";
        print_perceptual(diagnostics);std::cout<<",\"natural_statistics\":";print_nss(nss);
        const auto td=temporal.finish();
        std::cout<<",\"source_codec\":";json_string(media::source_codec_name(source_codec));
        std::cout<<",\"source_tags\":"<<static_cast<unsigned>(source_tags)
            <<",\"source_transfer_mask\":"<<transfer_mask
            <<",\"source_hdr_metadata_mask\":"<<source_hdr_metadata
            <<",\"source_bit_depth\":"<<(depth_mixed?0u:source_depth);
        std::cout<<",\"color_profile\":"<<color_profile
            <<",\"quality_sample_domain\":\""<<(color_profile>=4?"professional_rgb16_review_luma":color_profile?"native_normalized_y_prime":"decoded_sdr_luma")<<"\""
            <<",\"visual_sample_domain\":\""<<((color_profile==2||color_profile==3||color_profile>=5)?"hdr_tone_mapped_srgb16_grid":color_profile==4?"professional_sdr_rgb16_review_grid":color_profile?"p010_sdr_rgb16_grid":"decoded_sdr_rgb8_grid")<<"\""
            <<",\"temporal_quality\":{\"p90_blur\":"<<p90(quality_hist[0],blur_frames)
            <<",\"p90_noise\":"<<p90(quality_hist[1],robust_noise_frames)<<",\"p90_weak_grid\":"<<p90(quality_hist[2],video.samples)
            <<",\"near_identical_sample_transitions\":"<<td.near_repeats<<",\"sample_transitions\":"<<td.transitions
            <<",\"repeat_runs\":"<<td.repeat_runs<<",\"longest_repeat_run_transitions\":"<<td.longest_repeat_run
            <<",\"flash_candidates\":"<<td.flash_candidates<<",\"scene_cut_candidates\":"<<td.scene_cut_candidates
            <<",\"mean_luma_delta\":"<<td.mean_luma_delta<<",\"mean_detail_delta\":"<<td.mean_detail_delta
            <<",\"sample_period_ms\":"<<quality_period<<",\"scope\":"<<(all_frames?"\"decoded_frame_domain\"":"\"sample_domain_not_frame_cadence\"")<<"},\"frame_cadence\":";
        if(all_frames)std::cout<<"{\"frames\":"<<timing.frames<<",\"intervals\":"<<timing.intervals
            <<",\"regular_cadence_supported\":"<<(timing.regular_cadence_supported?"true":"false")
            <<",\"median_interval_ms\":"<<timing.median_interval_ms<<",\"p95_interval_ms\":"<<timing.p95_interval_ms
            <<",\"max_interval_ms\":"<<timing.max_interval_ms<<",\"nominal_fps\":"<<timing.nominal_fps
            <<",\"jitter_mad_ms\":"<<timing.jitter_mad_ms<<",\"long_gap_candidates\":"<<timing.long_gap_candidates
            <<",\"missing_nominal_slots\":"<<timing.missing_nominal_slots<<",\"repeat_transitions\":"<<timing.repeat_transitions
            <<",\"bracketed_hold_runs\":"<<timing.bracketed_hold_runs<<",\"bracketed_hold_transitions\":"<<timing.bracketed_hold_transitions
            <<",\"player_stall_observed\":null,\"scope\":\"decoded_pts_and_content_candidates\"}";
        else std::cout<<"null";
        std::cout<<",\"quality_pyramid\":";
        if(all_frames)print_pyramid(pyramid,w,h,n);else std::cout<<"null";
        std::cout<<",\"audio\":";
        if(audio)print_audio(media::analyze_audio(*audio));else std::cout<<"null";
        std::cout<<"}\n";return 0;
    }
    if(args.size()==6&&(args[0]=="audio-library-review-appcontainer"||args[0]=="audio-library-with-video-appcontainer")){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const media::WorkerLimits limits{256*1024*1024,120000,media::WorkerIsolation::app_container};
        const auto root=media::checked_absolute_path(args[5]);
        const auto within=[](const fs::path& base,const fs::path& child){
            const auto r=child.lexically_relative(base);
            return !r.empty()&&*r.begin()!="..";
        };
        if(within(root,layout.root)||within(layout.root,root))throw std::invalid_argument("Library/workspace overlap");
        struct Entry{fs::path path;media::AudioObservation observation;};
        std::vector<Entry> entries;
        std::size_t frames{},attempted{},unavailable{};
        const auto scan=media::scan_stream(root,[&](const media::MediaFile& file){
            auto extension=file.path.extension().u8string();
            for(auto& ch:extension)if(ch>=u8'A'&&ch<=u8'Z')ch=static_cast<char8_t>(ch-u8'A'+u8'a');
            const bool audio=extension==u8".wav"||extension==u8".mp3"||extension==u8".m4a"||extension==u8".flac";
            const bool video=args[0]=="audio-library-with-video-appcontainer"&&
                (extension==u8".mp4"||extension==u8".mov"||extension==u8".m4v");
            if(!audio&&!video)return true;
            if(++attempted>128)throw std::runtime_error("Audio library file budget exceeded");
            std::optional<media::AudioObservation> observation;
            try{observation=media::observe_audio(args[2],expected,layout.temporary,file.path,limits);}
            catch(const std::exception& error){
                if(audio)throw;
                ++unavailable;print_path(std::cerr,file.path);std::cerr<<": "<<error.what()<<'\n';return true;
            }
            if(observation->identity.size!=file.size||observation->frames.size()>800000-frames)
                throw std::runtime_error("Audio library identity or frame budget");
            frames+=observation->frames.size();entries.push_back({file.path,std::move(*observation)});
            return true;
        });
        if(!scan.complete())throw std::runtime_error("Audio inventory incomplete");
        struct Edge{std::size_t a,b;media::AudioMatch match;};
        std::vector<Edge> matches;
        std::size_t work{};
        for(std::size_t i=0;i<entries.size();++i)for(std::size_t j=i+1;j<entries.size();++j){
            const auto n=entries[i].observation.frames.size(),m=entries[j].observation.frames.size();
            const auto charge=std::min<std::size_t>(64,n)*m+std::min<std::size_t>(64,m)*n+16*std::min(n,m);
            if(charge>20000000-work)throw std::runtime_error("Audio library matching work budget exceeded");
            work+=charge;
            const auto match=media::compare_audio(entries[i].observation,entries[j].observation);
            if(match.verified)matches.push_back({i,j,match});
        }
        for(const auto& e:entries)if(media::FileReader(e.path).identity()!=e.observation.identity)
            throw std::runtime_error("Audio library changed during matching");
        std::cout<<std::setprecision(17)<<"{\"review_only\":true,\"mutation_authorized\":false,\"complete\":"<<(unavailable?"false":"true")
            <<",\"unavailable\":"<<unavailable<<",\"files\":[";
        bool first=true;
        for(const auto& e:entries){
            if(!first)std::cout<<',';
            first=false;
            const auto value=e.path.generic_u8string();json_string({reinterpret_cast<const char*>(value.data()),value.size()});
        }
        std::cout<<"],\"pairs\":[";first=true;
        for(const auto& e:matches){
            if(!first)std::cout<<',';
            first=false;
            std::cout<<"{\"left\":"<<e.a<<",\"right\":"<<e.b<<",\"matched\":"<<e.match.matched
                <<",\"left_coverage\":"<<e.match.left_coverage<<",\"right_coverage\":"<<e.match.right_coverage
                <<",\"mean_similarity\":"<<e.match.mean_similarity<<'}';
        }
        std::cout<<"]}\n";return unavailable?2:0;
    }
    if((args.size()==6&&args[0]=="audio-fingerprint-appcontainer")||
       (args.size()==7&&args[0]=="audio-channel-fingerprint-appcontainer")){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const media::WorkerLimits limits{256*1024*1024,120000,media::WorkerIsolation::app_container};
        const auto before=media::fingerprint(args[5]);
        const auto channel=args.size()==7?unsigned_value(args[6]):0;
        if(args.size()==7&&(!channel||channel>media::audio_channel_limit))throw std::invalid_argument("Invalid selected audio channel");
        const auto observation=media::observe_audio(args[2],expected,layout.temporary,args[5],limits,{},static_cast<unsigned>(channel));
        if(observation.identity!=before.identity||media::FileReader(args[5]).identity()!=before.identity)
            throw std::runtime_error("Audio source identity changed");
        std::cout<<"{\"schema\":2,\"hop_ms\":"<<media::audio_hop_ms<<",\"source_sha256\":";json_string(before.sha256);
        std::cout<<",\"selected_channel\":"<<channel<<",\"frames\":[";
        bool first=true;
        constexpr char hex[]="0123456789abcdef";
        for(const auto& frame:observation.frames){
            if(!first)std::cout<<',';
            first=false;
            std::cout<<'['<<frame.peak<<",\"";
            for(const auto v:frame.bands)std::cout<<hex[v>>4]<<hex[v&15];
            std::cout<<"\"]";
        }
        std::cout<<"]}\n";return 0;
    }
    if(args.size()==7&&args[0]=="audio-compare-appcontainer"){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const media::WorkerLimits limits{256*1024*1024,120000,media::WorkerIsolation::app_container};
        const auto a=media::observe_audio(args[2],expected,layout.temporary,args[5],limits);
        const auto b=media::observe_audio(args[2],expected,layout.temporary,args[6],limits);
        const auto result=media::compare_audio(a,b);
        std::cout<<std::setprecision(17)<<"{\"review_only\":true,\"verified\":"<<(result.verified?"true":"false")
            <<",\"matched\":"<<result.matched<<",\"left_start_ms\":"<<result.left_first*media::audio_hop_ms
            <<",\"right_start_ms\":"<<result.right_first*media::audio_hop_ms<<",\"mean_similarity\":"<<result.mean_similarity
            <<",\"left_coverage\":"<<result.left_coverage<<",\"right_coverage\":"<<result.right_coverage
            <<",\"left_rate\":"<<a.source_rate<<",\"right_rate\":"<<b.source_rate
            <<",\"left_channels\":"<<a.channels<<",\"right_channels\":"<<b.channels<<"}\n";return 0;
    }
    if((args.size()==6||args.size()==7)&&(args[0]=="video-paged-summary"||args[0]=="video-paged-summary-appcontainer")){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        media::WorkerLimits limits{256*1024*1024,120000};
        if(args[0]=="video-paged-summary-appcontainer")limits.isolation=media::WorkerIsolation::app_container;
        if(args.size()==7){
            const auto timeout=unsigned_value(args[6]);
            if(!timeout||timeout>600000)throw std::invalid_argument("Invalid video summary timeout");
            limits.timeout_ms=static_cast<unsigned>(timeout);
        }
        std::vector<std::uint64_t> starts;
        std::uint64_t last{};
        const auto result=media::stream_video_pages(args[2],expected,layout.temporary,args[5],1000,
            media::video_timeline_limit,static_cast<unsigned>(media::video_sample_limit),[&](std::span<const media::VideoSample> page){
                starts.push_back(page.front().frame.milliseconds);last=page.back().frame.milliseconds;
            },limits);
        std::cout<<"{\"samples\":"<<result.samples<<",\"first_ms\":"<<starts.front()
            <<",\"last_ms\":"<<last<<",\"pages\":[";
        bool first=true;
        for(const auto ms:starts){
            if(!first)std::cout<<',';
            first=false;
            std::cout<<ms;
        }
        std::cout<<"]}\n";return 0;
    }
    if(args.size()==6&&(args[0]=="video-inspect"||args[0]=="video-inspect-appcontainer")){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        media::WorkerLimits limits{256*1024*1024,120000};
        if(args[0]=="video-inspect-appcontainer")limits.isolation=media::WorkerIsolation::app_container;
        const auto result=media::observe_video(args[2],expected,layout.temporary,args[5],1000,limits);
        std::cout<<"{\"period_ms\":1000,\"samples\":[";
        bool first=true;
        for(const auto& sample:result.samples){
            if(!first)std::cout<<',';
            first=false;
            std::cout<<"{\"nominal_ms\":"<<sample.frame.milliseconds
                <<",\"actual_ms\":"<<sample.actual_milliseconds
                <<",\"width\":"<<sample.frame.grid.width<<",\"height\":"<<sample.frame.grid.height
                <<",\"rgb\":[";
            for(unsigned k=0;k<media::visual_dimensions;++k){
                if(k)std::cout<<',';
                std::cout<<std::lround(sample.frame.grid.values[k]*255.0f);
            }
            if(!sample.has_detail)throw std::runtime_error("Missing video detail evidence");
            std::cout<<"],\"color_profile\":"<<sample.color_profile<<",\"luma32\":[";
            for(unsigned k=0;k<media::detail_side*media::detail_side;++k){
                if(k)std::cout<<',';
                std::cout<<std::lround(sample.detail.luma[k]*255.0f);
            }
            std::cout<<"]}";
        }
        std::cout<<"]}\n";return 0;
    }
    if(args.size()==9&&args[0]=="video-edit-review-appcontainer"){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        const media::WorkerLimits limits{256*1024*1024,120000,media::WorkerIsolation::app_container};
        const auto period=[&](std::size_t index){
            const auto value=unsigned_value(args[index]);
            if(value>5000||!media::video_period_supported(static_cast<unsigned>(value)))throw std::invalid_argument("Edit sampling period");
            return static_cast<unsigned>(value);
        };
        const auto a=media::observe_video_paged(args[2],expected,layout.temporary,args[5],period(7),32768,limits,{},true);
        const auto b=media::observe_video_paged(args[2],expected,layout.temporary,args[6],period(8),32768,limits,{},true);
        const auto result=media::review_edits(a,b,1048576,33554432);
        std::cout<<std::setprecision(17)<<"{\"review_only\":true,\"mutation_authorized\":false,\"search_incomplete\":"<<(result.incomplete?"true":"false")
            <<",\"source_period_ms\":"<<a.period_ms<<",\"target_period_ms\":"<<b.period_ms
            <<",\"source_samples\":"<<a.samples.size()<<",\"target_samples\":"<<b.samples.size()
            <<",\"pair_checks\":"<<result.pair_checks<<",\"transition_checks\":"<<result.transition_checks
            <<",\"candidates\":"<<result.candidates<<",\"anchors\":"<<result.anchors<<",\"retrieval_work\":"<<result.retrieval_work
            <<",\"approximate_retrieval\":"<<(result.approximate_retrieval?"true":"false")<<",\"ambiguous\":"<<(result.ambiguous?"true":"false")
            <<",\"source_ambiguous\":"<<(result.source_ambiguous?"true":"false")
            <<",\"alternative_incomplete\":"<<(result.alternative_incomplete?"true":"false")
            <<",\"alternative_matched\":"<<result.alternative_matched
            <<",\"alternative_coverage_ratio\":"<<result.alternative_coverage_ratio
            <<",\"geometry_approximate\":"<<(result.geometry_approximate?"true":"false")<<",\"geometry_incomplete\":"<<(result.geometry_incomplete?"true":"false")
            <<",\"geometry_checks\":"<<result.geometry_checks
            <<",\"geometry_seed_checks\":"<<result.geometry_seed_checks
            <<",\"geometry_shortlist_pruned\":"<<result.geometry_shortlist_pruned
            <<",\"geometry_skipped_full_coverage\":"<<(result.geometry_skipped_full_coverage?"true":"false")<<",\"geometry_postings\":"<<result.geometry_postings
            <<",\"source_native_geometry_samples\":"<<result.source_native_geometry_samples<<",\"target_native_geometry_samples\":"<<result.target_native_geometry_samples
            <<",\"source_verified_coverage\":"<<result.source_verified_coverage
            <<",\"target_verified_coverage\":"<<result.target_verified_coverage<<",\"source_interval_coverage\":"<<result.source_interval_coverage
            <<",\"target_interval_coverage\":"<<result.target_interval_coverage<<",\"segments\":[";
        bool first=true;
        for(const auto& s:result.segments){
            if(!first)std::cout<<',';
            first=false;
            std::cout<<"{\"source_first\":"<<s.source_first<<",\"source_last\":"<<s.source_last
                <<",\"target_first\":"<<s.target_first<<",\"target_last\":"<<s.target_last<<",\"matched\":"<<s.matched
                <<",\"mean_similarity\":"<<s.mean_similarity<<",\"speed_ratio\":"<<s.speed_ratio
                <<",\"spatial_mode\":"<<static_cast<unsigned>(s.spatial)<<",\"reverse\":"<<(s.reverse?"true":"false")
                <<",\"geometric_anchors\":"<<s.geometric_anchors<<",\"representative_transform\":";
            if(s.geometric_anchors){
                std::cout<<'[';
                for(std::size_t k=0;k<s.representative_transform.size();++k){if(k)std::cout<<',';std::cout<<s.representative_transform[k];}
                std::cout<<']';
            }else std::cout<<"null";
            std::cout<<'}';
        }
        std::cout<<"]}\n";return 0;
    }
    if((args.size()==7&&(args[0]=="video-review"||args[0]=="video-review-appcontainer"||args[0]=="video-variable-review-appcontainer"||args[0]=="video-review-with-audio-appcontainer"))||
       (args.size()==9&&args[0]=="video-cross-rate-review-appcontainer")){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        media::WorkerLimits limits{256*1024*1024,120000};
        if(args[0]!="video-review")limits.isolation=media::WorkerIsolation::app_container;
        const bool cross_rate=args[0]=="video-cross-rate-review-appcontainer";
        const auto period=[&](std::size_t index){
            const auto value=unsigned_value(args[index]);
            if(value>5000||!media::video_period_supported(static_cast<unsigned>(value)))
                throw std::invalid_argument("Unsupported cross-rate sample period");
            return static_cast<unsigned>(value);
        };
        auto a=media::observe_video_paged(args[2],expected,layout.temporary,args[5],cross_rate?period(7):1000,32768,limits);
        auto b=media::observe_video_paged(args[2],expected,layout.temporary,args[6],cross_rate?period(8):1000,32768,limits);
        if(!cross_rate&&(a.samples.size()<3||b.samples.size()<3)){
            const auto dense_a=media::observe_video_paged(args[2],expected,layout.temporary,args[5],250,32768,limits);
            const auto dense_b=media::observe_video_paged(args[2],expected,layout.temporary,args[6],250,32768,limits);
            if(a.identity!=dense_a.identity||b.identity!=dense_b.identity)
                throw std::runtime_error("Video identity changed during short review");
            a=dense_a;b=dense_b;
        }
        const bool variable_only=cross_rate||args[0]=="video-variable-review-appcontainer";
        media::VideoReview result;
        if(!variable_only)result=a.samples.size()*b.samples.size()>262144?
            media::review_long_video(a,b).review:media::review_video(a,b);
        std::size_t variable_cells{},variable_alignment_work{};bool variable_attempted=false,variable_budget_exhausted=false;
        std::size_t previous_matches{};for(const auto& segment:result.segments)previous_matches+=segment.matched;
        if(variable_only||result.search_incomplete||result.segments.size()>=4||static_cast<double>(previous_matches)<.90*static_cast<double>(std::min(a.samples.size(),b.samples.size()))){
            auto variable=media::review_variable_speed(a,b,cross_rate?1048576u:262144u);
                    std::size_t variable_matches{};
                    for(const auto& segment:variable.review.segments)variable_matches+=segment.matched;
            variable_cells=variable.checked_cells;variable_alignment_work=variable.alignment_work;
            variable_attempted=variable.attempted;variable_budget_exhausted=variable.band_limited;
            if(variable_only||(!variable.review.segments.empty()&&variable_matches>previous_matches))
                result=std::move(variable.review);
        }
        bool adaptive_cross_rate=false;
        const bool left_short=a.samples.size()<=b.samples.size();
        const auto short_count=std::min(a.samples.size(),b.samples.size()),long_count=std::max(a.samples.size(),b.samples.size());
        const auto old_coverage=left_short?result.left_coverage:result.right_coverage;
        if(!cross_rate&&a.period_ms==1000&&b.period_ms==1000&&short_count<=12&&long_count>=4*short_count&&old_coverage<.90){
            auto dense=media::observe_video_paged(args[2],expected,layout.temporary,left_short?args[5]:args[6],250,64,limits);
            if(dense.identity!=(left_short?a.identity:b.identity))throw std::runtime_error("Adaptive short source changed");
            if(dense.samples.size()>=4&&long_count>=4){
                auto refined=media::review_variable_speed(left_short?dense:a,left_short?b:dense,1048576);
                variable_cells+=refined.checked_cells;variable_alignment_work+=refined.alignment_work;
                variable_attempted=variable_attempted||refined.attempted;
                variable_budget_exhausted=variable_budget_exhausted||refined.band_limited;
                const auto new_coverage=left_short?refined.review.left_coverage:refined.review.right_coverage;
                if(!refined.review.segments.empty()&&new_coverage>old_coverage+.02){
                    if(left_short)a=std::move(dense);else b=std::move(dense);
                    result=std::move(refined.review);adaptive_cross_rate=true;
                }
            }
        }
        std::optional<media::AudioMatch> audio_support;
        std::string audio_status="not_requested";
        if(args[0]=="video-review-with-audio-appcontainer"){
            try{
                const auto aa=media::observe_audio(args[2],expected,layout.temporary,args[5],limits);
                const auto bb=media::observe_audio(args[2],expected,layout.temporary,args[6],limits);
                if(aa.identity!=a.identity||bb.identity!=b.identity)throw std::runtime_error("Audio/video source identity changed");
                audio_support=media::compare_audio(aa,bb);audio_status="observed";
            }catch(const std::exception& error){audio_status="unavailable";std::cerr<<error.what()<<'\n';}
        }
        std::cout<<std::setprecision(17)<<"{\"period_ms\":"<<result.period_ms
            <<",\"left_samples\":"<<a.samples.size()<<",\"right_samples\":"<<b.samples.size()
            <<",\"left_coverage\":"<<result.left_coverage<<",\"right_coverage\":"<<result.right_coverage
            <<",\"segments\":[";
        bool first=true;
        for(const auto& s:result.segments){
            if(!first)std::cout<<',';
            first=false;
            std::cout<<"{\"left_start_ms\":"<<s.left_first*result.period_ms
                <<",\"left_end_ms\":"<<s.left_last*result.period_ms
                <<",\"right_start_ms\":"<<s.right_first*result.right_period()
                <<",\"right_end_ms\":"<<s.right_last*result.right_period()
                <<",\"matched\":"<<s.matched<<",\"mean_similarity\":"<<s.mean_similarity
                <<",\"speed_ratio\":"<<s.speed_ratio<<",\"spatial_mode\":"<<static_cast<unsigned>(s.mode)<<'}';
        }
        std::cout<<"],\"search_incomplete\":"<<(result.search_incomplete?"true":"false")<<",\"search_work\":"<<result.search_work;
        if(variable_only||variable_attempted)std::cout<<",\"variable_attempted\":"<<(variable_attempted?"true":"false")
            <<",\"variable_budget_exhausted\":"<<(variable_budget_exhausted?"true":"false")<<",\"variable_cells\":"<<variable_cells
            <<",\"variable_alignment_work\":"<<variable_alignment_work<<",\"variable_max_step\":"<<media::variable_max_step
            <<",\"adaptive_cross_rate\":"<<(adaptive_cross_rate?"true":"false");
        if(result.right_period_ms)std::cout<<",\"left_period_ms\":"<<result.period_ms<<",\"right_period_ms\":"<<result.right_period()
            <<",\"left_verified_coverage\":"<<result.left_verified_coverage<<",\"right_verified_coverage\":"<<result.right_verified_coverage;
        if(args[0]=="video-review-with-audio-appcontainer"){
            std::cout<<",\"audio_status\":";json_string(audio_status);
            if(audio_support)std::cout<<",\"audio_support\":{\"verified\":"<<(audio_support->verified?"true":"false")
                <<",\"matched\":"<<audio_support->matched<<",\"mean_similarity\":"<<audio_support->mean_similarity
                <<",\"left_coverage\":"<<audio_support->left_coverage<<",\"right_coverage\":"<<audio_support->right_coverage<<'}';
        }
        std::cout<<"}\n";return 0;
    }
    if(args.size()==7&&(args[0]=="video-compare"||args[0]=="video-compare-appcontainer")){
        const auto layout=media::open_workspace_layout(args[1]);
        const media::ArtifactExpectation expected{unsigned_value(args[3]),args[4].string()};
        media::WorkerLimits limits{256*1024*1024,120000};
        if(args[0]=="video-compare-appcontainer")limits.isolation=media::WorkerIsolation::app_container;
        // A sparse result is only diagnostic: short or offset clips can miss the
        // five-second grid. Always perform the independent one-second review.
        const auto a=media::observe_video(args[2],expected,layout.temporary,args[5],5000,limits);
        const auto b=media::observe_video(args[2],expected,layout.temporary,args[6],5000,limits);
        const auto coarse=media::compare_video(a,b,.97,1);
        const auto dense_a=media::observe_video(args[2],expected,layout.temporary,args[5],1000,limits);
        const auto dense_b=media::observe_video(args[2],expected,layout.temporary,args[6],1000,limits);
        if(a.identity!=dense_a.identity||b.identity!=dense_b.identity)
            throw std::runtime_error("Video identity changed between sampling passes");
        const auto dense=media::compare_video(dense_a,dense_b,.97,3);
        // Scores are candidate evidence, not a deletion or duplicate verdict.
        std::cout<<std::setprecision(17)<<"{\"coarse_frames\":"<<coarse.alignment.frames
            <<",\"dense_frames\":"<<dense.alignment.frames
            <<",\"left_samples\":"<<dense_a.samples.size()
            <<",\"right_samples\":"<<dense_b.samples.size()
            <<",\"left_start_ms\":"<<dense.alignment.left_start*1000
            <<",\"right_start_ms\":"<<dense.alignment.right_start*1000
            <<",\"mean_similarity\":"<<dense.alignment.mean_similarity
            <<",\"left_coverage\":"<<dense.left_coverage
            <<",\"right_coverage\":"<<dense.right_coverage<<"}\n";
        return 0;
    }
    if((args.size()==7&&(args[0]=="image-compare"||args[0]=="image-compare-appcontainer"))||(args.size()==4&&args[0]=="image-compare-bmp")){
        const bool isolated=args.size()==7;
        fs::path worker;
        media::ArtifactExpectation expected;
        if(isolated){worker=args[2];expected={unsigned_value(args[3]),args[4].string()};}
        media::WorkerLimits limits{};
        if(args[0]=="image-compare-appcontainer")limits=media::large_image_limits();
        const auto left=media::observe_image(args[1],args[args.size()-2],worker,expected,{},limits);
        const auto right=media::observe_image(args[1],args.back(),worker,expected,{},limits);
        const auto match=media::compare_images(left.signature,right.signature);
        std::cout<<std::setprecision(17)<<match.similarity<<' '<<match.left_region<<' '
            <<match.right_region<<' '<<match.quarter_turns<<' '
            <<left.feature_cache_hit<<' '<<right.feature_cache_hit<<'\n';
        return 0;
    }
    if(args.size()==2&&args[0]=="workspace-settings"){
        print_settings(media::load_workspace_settings(args[1]));return 0;
    }
    if(args.size()==7&&args[0]=="workspace-settings-set"){
        print_settings(media::save_workspace_settings(args[1],
            {worker_count(args[3]),worker_count(args[4]),worker_count(args[5]),unsigned_value(args[6])},
            unsigned_value(args[2])));
        return 0;
    }
    if(args.size()==3&&args[0]=="workspace-duplicates"){
        const auto report=media::workspace_exact_duplicates(args[1],args[2]);
        issues(report.issues);
        if(!report.complete())return 1;
        for(const auto& group:report.groups)for(const auto& member:group.files){
            std::cout<<member.fingerprint.sha256<<"  ";print_path(std::cout,member.path);std::cout<<'\n';
        }
        return 0;
    }
    if(args.size()==3&&args[0]=="duplicates-external"){
        const auto layout=media::open_workspace_layout(args[1]);
        const auto result=media::workspace_external_duplicates(args[1],args[2]);
        if(!result.published){issues(result.issues);return 1;}
        media::FingerprintCache cache(layout.cache/"external.sqlite",media::DatabaseOpenPolicy::trusted_shared);
        issues(result.issues);
        if(!result.published)return 1;
        std::cout<<"Verified groups: "<<result.groups<<"\nMembers: "<<result.members<<"\n";
        media::ExternalCursor cursor{result.generation,{},{}};
        for(;;){
            const auto page=cache.external_duplicates_page(cursor);
            for(const auto& member:page.members){
                std::cout<<member.digest<<"  ";print_path(std::cout,member.path);std::cout<<'\n';
            }
            if(!page.has_more)break;
            cursor=page.next;
        }
        return 0;
    }
    if(args.size()==2&&args[0]=="workspace-init"){
        static_cast<void>(media::create_workspace_layout(args[1]));
        std::cout<<"Private workspace created.\n";
        return 0;
    }
    if((args.size()==3&&args[0]=="workspace-index")||(args.size()==4&&args[0]=="workspace-rebuild")){
        const auto result=args.size()==3?media::refresh_workspace_index(args[1],args[2]):
            media::rebuild_workspace_index(args[1],args[2],args[3].string());
        std::cout<<"Index published: "<<(result.refresh.published?"yes":"no")
                 <<"\nGeneration: "<<result.refresh.generation<<"\n";
        issues(result.refresh.issues);
        if(!result.completion_recorded)std::cerr<<"Completion diagnostic was not persisted.\n";
        if(result.refresh.published){std::cout<<"Database: ";print_path(std::cout,result.database);std::cout<<'\n';}
        return result.refresh.published&&result.completion_recorded?0:1;
    }
    if (args.size() == 1 || (args.size() == 2 && args[0] == "scan")) {
        const auto result = media::scan(args.back());
        std::size_t images = 0, videos = 0, other = 0;
        for (const auto& file : result.files) {
            switch (file.kind) {
                case media::MediaKind::image: ++images; break;
                case media::MediaKind::video: ++videos; break;
                case media::MediaKind::other: ++other; break;
            }
        }
        std::cout << "Images: " << images << "\nVideos: " << videos
                  << "\nOther: " << other << "\nSkipped links: " << result.skipped_links
                  << "\nIssues: " << result.issues.size() << '\n';
        issues(result.issues);
        return result.complete() ? 0 : 1;
    }
    if ((args.size() == 2 || args.size() == 3) && args[0] == "duplicates") {
        const auto hardware=media::discover_hardware();
        const auto workers = args.size() == 3 ? worker_count(args[2]) : media::recommended_workers(hardware);
        const auto topology=media::discover_storage_topology(args[1]);
        const auto io=media::recommended_io_limits(hardware,topology);
        if(const auto volume=media::discover_volume_identity(args[1]);volume&&topology.complete){
            std::vector<std::uint32_t> disks;
            for(const auto& disk:topology.disks)disks.push_back(disk.disk_number);
            media::shared_io_scheduler().register_volume_disks(*volume,disks);
        }
        media::shared_io_scheduler().update_limits(io.global,io.per_volume);
        const auto inventory = media::scan(args[1]);
        const auto report = media::find_exact_duplicates(inventory, workers);
        std::cout << "Verified duplicate groups: " << report.groups.size()
                  << "\nHashed files: " << report.hashed_files
                  << "\nCache hits: " << report.cache_hits
                  << "\nHardlink aliases skipped: " << report.hardlink_aliases << '\n';
        for (const auto& group : report.groups) {
            std::cout << "SHA-256: " << group.files.front().fingerprint.sha256 << '\n';
            for (const auto& file : group.files) {
                std::cout << "  ";
                print_path(std::cout, file.path);
                std::cout << '\n';
            }
        }
        issues(report.issues);
        if (!report.complete()) std::cerr << "Incomplete report; do not apply file operations.\n";
        return report.complete() ? 0 : 1;
    }
    if (args.size() >= 3 && args[0] == "rename-preview" && args.size() % 2 == 1) {
        std::vector<media::RenameRequest> requests;
        for (std::size_t i = 1; i < args.size(); i += 2)
            requests.push_back({args[i], args[i + 1]});
        const auto plan = media::plan_renames(requests);
        issues(plan.issues);
        for (const auto& entry : plan.entries) {
            print_path(std::cout, entry.source);
            std::cout << " -> ";
            print_path(std::cout, entry.destination);
            std::cout << '\n';
        }
        std::cout << "Preview only. No files were modified.\n";
        return plan.valid() ? 0 : 1;
    }
    std::cerr << "Usage:\n  media_cli scan <directory>\n"
              << "  media_cli image-compare <workspace> <worker> <worker-bytes> <worker-sha256> <left> <right>\n"
              << "  media_cli image-compare-appcontainer <workspace> <worker> <worker-bytes> <worker-sha256> <left> <right>\n"
              << "  media_cli video-paged-summary <workspace> <worker> <worker-bytes> <worker-sha256> <source>\n"
              << "  media_cli video-paged-summary-appcontainer <workspace> <worker> <worker-bytes> <worker-sha256> <source>\n"
              << "  media_cli video-inspect <workspace> <worker> <worker-bytes> <worker-sha256> <source>\n"
              << "  media_cli video-inspect-appcontainer <workspace> <worker> <worker-bytes> <worker-sha256> <source>\n"
              << "  media_cli video-review <workspace> <worker> <worker-bytes> <worker-sha256> <left> <right>\n"
              << "  media_cli video-review-appcontainer <workspace> <worker> <worker-bytes> <worker-sha256> <left> <right>\n"
              << "  media_cli video-compare <workspace> <worker> <worker-bytes> <worker-sha256> <left> <right>\n"
              << "  media_cli video-compare-appcontainer <workspace> <worker> <worker-bytes> <worker-sha256> <left> <right>\n"
              << "  media_cli image-compare-bmp <workspace> <left> <right>\n"
              << "  media_cli verify-migration-fixture <workspace>\n"
              << "  media_cli storage-probe <directory>\n"
              << "  media_cli workspace-settings <workspace>\n"
              << "  media_cli workspace-settings-set <workspace> <generation> <workers> <io-global> <io-volume> <pages>\n"
              << "  media_cli workspace-duplicates <workspace> <library>\n"
              << "  media_cli duplicates-external <workspace> <library>\n"
              << "  media_cli duplicates <directory> [workers]\n"
              << "  media_cli rename-preview <source> <filename> [<source> <filename> ...]\n";
    return 2;
}
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        std::vector<fs::path> args;
        for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
        return run(args);
    } catch (const std::system_error& error) {
        std::cerr << "Operation failed [" << media::fault_name(media::classify_storage_error(error.code()))
                  << "]: " << error.what() << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "Operation failed: " << error.what() << '\n';
        return 1;
    }
}
