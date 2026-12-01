#include "media/onnx_inference.hpp"
#include <bit>
#include <charconv>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
namespace fs=std::filesystem;
namespace {
unsigned number(const fs::path& path){
    const auto value=path.string();
    unsigned result{};
    const auto parsed=std::from_chars(value.data(),value.data()+value.size(),result);
    if(parsed.ec!=std::errc{}||parsed.ptr!=value.data()+value.size())throw std::invalid_argument("Invalid integer");
    return result;
}
std::vector<float> read_tensor(const fs::path& path){
    constexpr std::size_t count=3*224*224;
    static_assert(sizeof(float)==4&&std::numeric_limits<float>::is_iec559);
    media::FileReader reader(path);
    const auto before=reader.identity();
    if(before.size!=count*4)throw std::invalid_argument("Unexpected input tensor size");
    std::vector<std::byte> raw(count*4);
    std::size_t offset{};
    while(offset<raw.size()){
        const auto n=reader.read(std::span(raw).subspan(offset));
        if(!n)throw std::runtime_error("Incomplete input tensor");
        offset+=n;
    }
    if(reader.identity()!=before)throw std::runtime_error("Input tensor changed");
    std::vector<float> result(count);
    for(std::size_t i=0;i<count;++i){
        std::uint32_t word{};
        for(unsigned b=0;b<4;++b)word|=std::to_integer<std::uint32_t>(raw[i*4+b])<<(8*b);
        result[i]=std::bit_cast<float>(word);
    }
    return result;
}
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv){
#else
int main(int argc,char** argv){
#endif
    try{
        if(argc<7||argc>22)throw std::invalid_argument("Usage: media_onnx_probe <model> <bytes> <sha256> <dimensions> <threads> <tensor> [...]");
        media::CpuEmbeddingModel model(fs::path(argv[1]),{number(fs::path(argv[2])),fs::path(argv[3]).string()},
            number(fs::path(argv[4])),number(fs::path(argv[5])));
        std::cout<<std::setprecision(std::numeric_limits<float>::max_digits10);
        for(int i=6;i<argc;++i){
            const auto input=read_tensor(fs::path(argv[i]));
            const auto output=model.infer(input);
            for(std::size_t j=0;j<output.size();++j){if(j)std::cout<<' ';std::cout<<output[j];}
            std::cout<<'\n';
        }
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
