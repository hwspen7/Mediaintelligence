#include "storage_engine/inventory.hpp"
#include "storage_engine/image_format_registry.hpp"
#include "storage_engine/audio_format_registry.hpp"
#include "storage_engine/media_formats.hpp"
#include "storage_engine/file_reader.hpp"
#include "system_security/private_workspace.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Sandbox {
    fs::path path;
    Sandbox() {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            auto candidate = fs::temp_directory_path() /
                ("media-inventory-" + std::to_string(seed) + "-" + std::to_string(i));
            if (fs::create_directory(candidate)) {
                path = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("Unable to create isolated test directory");
    }
    ~Sandbox() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

void write(const fs::path& path, const char* content) {
    std::ofstream file(path, std::ios::binary);
    file << content;
    file.close();
    require(static_cast<bool>(file), "Fixture write failed");
}
}
int main() {
    try {
        require(media::valid_format_registry(),"Unique discovery registry");
        require(media::image_format_registry.size()==media::format_count(media::FormatFamily::image),"Image registry coverage");
        require(media::audio_extensions.size()==media::format_count(media::FormatFamily::audio),"Audio registry coverage");
        for(const auto ext:media::audio_extensions)require(media::audio_extension(ext),"Derived audio registry membership");
        require(media::find_image_format(u8".JPEG")==media::find_image_format(u8".jpeg"),"Case-insensitive image metadata");
        require(media::professional_raw_extension(u8".NEF")&&!media::professional_raw_extension(u8".png"),"Canonical RAW metadata");
        for(const auto& entry:media::media_formats){
            std::u8string name=u8"fixture";
            for(auto c:entry.extension)name+=c>=u8'a'&&c<=u8'z'?static_cast<char8_t>(c-u8'a'+u8'A'):c;
            require(media::find_format(fs::path(name).extension().u8string())==&entry,"Case-insensitive discovery");
            const auto expected=entry.family==media::FormatFamily::image?media::MediaKind::image:
                entry.family==media::FormatFamily::video?media::MediaKind::video:media::MediaKind::other;
            require(media::classify(fs::path(name))==expected,"Shared inventory discovery");
            require(media::audio_extension(entry.extension)==(entry.family==media::FormatFamily::audio),"Audio discovery consistency");
        }
        Sandbox sandbox;
        const auto root = sandbox.path / "library";
        fs::create_directories(root / "nested");
        write(root / "PHOTO.JPG", "photo");
        write(root / "nested" / "clip.MP4", "video");
        write(root / "notes.txt", "notes");
        write(root / fs::path(u8"\u7167\u7247.png"), "image");
        const auto outside = sandbox.path / "outside";
        fs::create_directory(outside);
        write(outside / "outside.jpg", "outside");
        std::error_code link_error;
        fs::create_directory_symlink(outside, root / "link", link_error);
        const auto result = media::scan(root);
        require(result.complete(), "Normal scan must complete");
        require(result.files.size() == 4, "Unexpected inventory count");
        require(std::ranges::count(result.files, media::MediaKind::image,
                                  &media::MediaFile::kind) == 2, "Image classification");
        require(std::ranges::count(result.files, media::MediaKind::video,
                                  &media::MediaFile::kind) == 1, "Video classification");
        require(std::ranges::is_sorted(result.files, {}, &media::MediaFile::path),
                "Inventory order must be deterministic");
        require(std::ranges::all_of(result.files, [](const auto& f) {
            return f.size == 5;
        }), "File size mismatch");
        if (!link_error) {
            require(result.skipped_links == 1, "Directory link must be skipped");
            require(!media::scan(root / "link").complete(), "Linked root must be rejected");
        } else {
            std::cout << "Directory link fixture unavailable: " << link_error.message() << '\n';
        }
        require(!media::scan(root / "missing").complete(), "Missing root must fail");
        require(!media::scan(root / "PHOTO.JPG").complete(), "File root must fail");
        std::stop_source source;
        source.request_stop();
        const auto stopped = media::scan(root, source.get_token());
        require(stopped.cancelled && !stopped.complete() && stopped.files.empty(),
                "Pre-cancelled scan must not enumerate files");
        require(fs::file_size(root / "PHOTO.JPG") == 5, "Source was changed");
        require(fs::exists(outside / "outside.jpg"), "External file was changed");
        require(media::classify("example.unknown") == media::MediaKind::other,
                "Unknown extension must remain unclassified");
        for(const auto& entry:media::image_format_registry){
            fs::path candidate="sample";
            candidate+=fs::path(entry.extension);
            require(media::classify(candidate)==media::MediaKind::image,
                    "Registered image extension missing from inventory");
        }
        for(const auto ext:{u8".heic",u8".heif",u8".avif",u8".jxl"}){
            const auto* format=media::find_image_format(ext);
            require(format&&format->native_rgb8_single_frame==media::professional_raw_available,
                    "Professional still capability must match configured SDK");
        }
        require(media::find_image_format(u8".heics")&&!media::find_image_format(u8".heics")->native_rgb8_single_frame,
                "Sequence discovery must not imply single-frame decoding");
#ifdef _WIN32
        const auto workspace=media::create_workspace_layout(sandbox.path/"snapshot-workspace");
        const auto original=root/"PHOTO.JPG";
        const auto expected=media::fingerprint(original);
        const auto evidence=media::ReadOnlyMediaSnapshot::hash_source(original);
        require(evidence.size==expected.identity.size&&evidence.sha256==expected.sha256,"Read-only content evidence");
        bool cancelled=false;
        try{static_cast<void>(media::ReadOnlyMediaSnapshot::hash_source(original,source.get_token()));}
        catch(const media::Cancelled&){cancelled=true;}
        require(cancelled,"Read-only evidence cancellation");
        fs::path staged;
        {
            media::ReadOnlyMediaSnapshot snapshot(original,workspace.root);
            staged=snapshot.path();
            require(staged!=original&&media::fingerprint(staged).sha256==expected.sha256,"Read-only snapshot content");
            require(media::fingerprint(original).identity==expected.identity,"Read-only snapshot source identity");
            std::ofstream blocked(original,std::ios::binary|std::ios::app);
            require(!blocked.is_open(),"Snapshot must hold source against writes");
        }
        require(!fs::exists(staged)&&!fs::exists(staged.parent_path()),"Snapshot cleanup");
        require(media::fingerprint(original).sha256==expected.sha256,"Snapshot source preservation");
#endif
        std::cout << "Inventory tests passed.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
