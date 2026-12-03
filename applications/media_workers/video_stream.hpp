#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objidl.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <algorithm>
#include <new>
namespace media_worker {
struct FileSource {
    HANDLE handle;std::uint64_t length;std::mutex mutex;
    FileSource(HANDLE h,std::uint64_t n):handle(h),length(n){}
    ~FileSource(){CloseHandle(handle);}
};
class VideoStream final:public IStream {
    std::atomic<ULONG> refs_{1};
    std::shared_ptr<FileSource> source_;
    std::mutex cursor_mutex_;
    std::uint64_t cursor_{};
public:
    explicit VideoStream(std::shared_ptr<FileSource> source,std::uint64_t cursor=0):source_(std::move(source)),cursor_(cursor){}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) override{
        if(!out)return E_POINTER;*out=nullptr;
        if(id==IID_IUnknown||id==IID_ISequentialStream||id==IID_IStream){*out=static_cast<IStream*>(this);AddRef();return S_OK;}
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override{return ++refs_;}
    ULONG STDMETHODCALLTYPE Release() override{const auto n=--refs_;if(!n)delete this;return n;}
    HRESULT STDMETHODCALLTYPE Read(void* out,ULONG requested,ULONG* got) override{
        if(got)*got=0;if(!out&&requested)return STG_E_INVALIDPOINTER;
        std::lock_guard cursor_lock(cursor_mutex_);std::lock_guard file_lock(source_->mutex);
        const auto n=static_cast<DWORD>(std::min<std::uint64_t>(requested,source_->length-cursor_));
        if(!n)return requested?S_FALSE:S_OK;
        LARGE_INTEGER offset{};offset.QuadPart=static_cast<LONGLONG>(cursor_);
        if(!SetFilePointerEx(source_->handle,offset,nullptr,FILE_BEGIN))return STG_E_READFAULT;
        DWORD actual{};if(!ReadFile(source_->handle,out,n,&actual,nullptr)||actual!=n)return STG_E_READFAULT;
        cursor_+=actual;if(got)*got=actual;return actual==requested?S_OK:S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Write(const void*,ULONG,ULONG* written) override{if(written)*written=0;return STG_E_ACCESSDENIED;}
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER movement,DWORD origin,ULARGE_INTEGER* position) override{
        std::lock_guard lock(cursor_mutex_);std::uint64_t base{};
        if(origin==STREAM_SEEK_CUR)base=cursor_;
        else if(origin==STREAM_SEEK_END)base=source_->length;
        else if(origin!=STREAM_SEEK_SET)return STG_E_INVALIDFUNCTION;
        const auto delta=movement.QuadPart;
        if(delta<0){
            const auto magnitude=static_cast<std::uint64_t>(-(delta+1))+1;
            if(magnitude>base)return STG_E_INVALIDFUNCTION;
            base-=magnitude;
        }else{
            const auto magnitude=static_cast<std::uint64_t>(delta);
            if(magnitude>source_->length-base)return STG_E_INVALIDFUNCTION;
            base+=magnitude;
        }
        cursor_=base;if(position)position->QuadPart=cursor_;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override{return STG_E_ACCESSDENIED;}
    HRESULT STDMETHODCALLTYPE CopyTo(IStream*,ULARGE_INTEGER,ULARGE_INTEGER*,ULARGE_INTEGER*) override{return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override{return STG_E_ACCESSDENIED;}
    HRESULT STDMETHODCALLTYPE Revert() override{return STG_E_ACCESSDENIED;}
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER,ULARGE_INTEGER,DWORD) override{return STG_E_INVALIDFUNCTION;}
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER,ULARGE_INTEGER,DWORD) override{return STG_E_INVALIDFUNCTION;}
    HRESULT STDMETHODCALLTYPE Stat(STATSTG* result,DWORD flags) override{
        if(!result)return E_POINTER;*result={};
        if(flags!=STATFLAG_DEFAULT&&flags!=STATFLAG_NONAME&&flags!=STATFLAG_NOOPEN)return STG_E_INVALIDFLAG;
        result->type=STGTY_STREAM;result->cbSize.QuadPart=source_->length;result->grfMode=STGM_READ;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IStream** out) override{
        if(!out)return E_POINTER;*out=nullptr;
        std::lock_guard lock(cursor_mutex_);
        *out=new(std::nothrow) VideoStream(source_,cursor_);return *out?S_OK:E_OUTOFMEMORY;
    }
};
}
