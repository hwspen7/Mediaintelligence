#include "media/duplicates.hpp"
#include "media/platform_resources.hpp"
#include "media/io_scheduler.hpp"
#include "media/rename_plan.hpp"
#include "media/workspace_index.hpp"
#include <charconv>
#include <iostream>
#include <stdexcept>
#include <string_view>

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
int run(const std::vector<fs::path>& args) {
    if(args.size()==3&&args[0]=="duplicates-external"){
        const auto layout=media::open_workspace_layout(args[1]);
        media::FingerprintCache cache(layout.cache/"external.sqlite",media::DatabaseOpenPolicy::trusted_shared);
        const auto settings=cache.load_settings().value;
        static_cast<void>(cache.set_database_page_limit(settings.database_pages));
        const auto result=cache.refresh_external_duplicates(args[2]);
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
