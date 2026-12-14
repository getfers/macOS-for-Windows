#include "Media.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
namespace mc = winrt::Windows::Media::Control;
namespace streams = winrt::Windows::Storage::Streams;
using Manager = mc::GlobalSystemMediaTransportControlsSessionManager;
using Session = mc::GlobalSystemMediaTransportControlsSession;
using PlaybackStatus = mc::GlobalSystemMediaTransportControlsSessionPlaybackStatus;
using namespace std::chrono_literals;

struct Media::State {
    HWND host;
    std::mutex lock;
    std::condition_variable changed;
    std::deque<MediaCommand> pending;
    NowPlaying last;
    std::atomic<int> desiredVolume{0};
    bool stop{};
    explicit State(HWND h) : host(h) {}
    void push(MediaCommand cmd) {
        std::lock_guard guard(lock);
        if (stop) return;
        if ((cmd == MediaCommand::refresh || cmd == MediaCommand::playback || cmd==MediaCommand::setVolume) &&
            std::find(pending.begin(),pending.end(),cmd) != pending.end()) return;
        pending.push_back(cmd);
        changed.notify_one();
    }
};
namespace {
template<class T> auto result(T op) {
    if (op.wait_for(2s) == winrt::Windows::Foundation::AsyncStatus::Started) {
        op.Cancel();
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    }
    return op.GetResults();
}
std::shared_ptr<const std::vector<BYTE>> artwork(const streams::IRandomAccessStreamReference& ref) {
    if (!ref) return {};
    auto stream = result(ref.OpenReadAsync());
    auto size = stream.Size();
    if (!size || size > MAXDWORD) return {};
    streams::DataReader reader(stream.GetInputStreamAt(0));
    auto bytes=std::make_shared<std::vector<BYTE>>();
    while(bytes->size()<size) {
        const auto start=bytes->size();
        const auto chunk=uint32_t(std::min<uint64_t>(size-start,1024*1024));
        const auto count=result(reader.LoadAsync(chunk));
        if(!count) return {};
        bytes->resize(start+count);
        reader.ReadBytes(winrt::array_view<uint8_t>(bytes->data()+start,bytes->data()+start+count));
    }
    return bytes;
}
int endpointVolume(MediaCommand cmd,int desired) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioEndpointVolume> volume;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&enumerator)));
    check(enumerator->GetDefaultAudioEndpoint(eRender,eMultimedia,&device));
    check(device->Activate(__uuidof(IAudioEndpointVolume),CLSCTX_INPROC_SERVER,nullptr,
                           reinterpret_cast<void**>(volume.GetAddressOf())));
    float value{};
    check(volume->GetMasterVolumeLevelScalar(&value));
    if (cmd == MediaCommand::louder || cmd == MediaCommand::quieter || cmd==MediaCommand::setVolume) {
        value = cmd==MediaCommand::setVolume ? desired/100.f :
            std::clamp(value + (cmd == MediaCommand::louder ? .05f : -.05f),0.f,1.f);
        check(volume->SetMasterVolumeLevelScalar(value,nullptr));
    }
    return static_cast<int>(std::lround(100 * value));
}
}
Media::Media(HWND host) : state_(std::make_shared<State>(host)), thread_(run,state_) {}
Media::~Media() {
    { std::lock_guard lock(state_->lock); state_->stop = true; }
    state_->changed.notify_one();
    if (thread_.joinable()) thread_.join();
}
void Media::command(MediaCommand c) { state_->push(c); }
void Media::setVolume(int value) {
    state_->desiredVolume=std::clamp(value,0,100);
    state_->push(MediaCommand::setVolume);
}
NowPlaying Media::snapshot() const { std::lock_guard guard(state_->lock); return state_->last; }

void Media::run(std::shared_ptr<State> s) {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        struct Apartment { ~Apartment(){ winrt::uninit_apartment(); } } apartment;
        Manager manager{nullptr};
        Session session{nullptr};
        Manager::CurrentSessionChanged_revoker selected;
        Manager::SessionsChanged_revoker sessions;
        Session::PlaybackInfoChanged_revoker playback;
        Session::MediaPropertiesChanged_revoker properties;
        auto event = [weak=std::weak_ptr<State>(s)](MediaCommand c){
            return [weak,c](auto&&,auto&&){ if (auto state=weak.lock()) state->push(c); };
        };
        s->push(MediaCommand::refresh);
        s->push(MediaCommand::volume);
        NowPlaying out;
        for (;;) {
            MediaCommand cmd;
            {
                std::unique_lock lock(s->lock);
                s->changed.wait(lock,[&]{return s->stop || !s->pending.empty();});
                if (s->stop) break;
                cmd = s->pending.front(); s->pending.pop_front();
            }
            try {
                if (cmd == MediaCommand::volume || cmd == MediaCommand::louder || cmd == MediaCommand::quieter || cmd==MediaCommand::setVolume)
                    out.volume = endpointVolume(cmd,s->desiredVolume.load());
                else {
                    if(!manager) {
                        manager=result(Manager::RequestAsync());
                        selected=manager.CurrentSessionChanged(winrt::auto_revoke,event(MediaCommand::refresh));
                        sessions=manager.SessionsChanged(winrt::auto_revoke,event(MediaCommand::refresh));
                    }
                    auto current = manager.GetCurrentSession();
                    if(!current) {
                        for(const auto& candidate:manager.GetSessions()) {
                            if(!current) current=candidate;
                            auto info=candidate.GetPlaybackInfo();
                            if(info && info.PlaybackStatus()==PlaybackStatus::Playing) {current=candidate;break;}
                        }
                    }
                    const bool changed=current!=session;
                    if (changed) {
                        properties.revoke(); playback.revoke();
                        session = current;
                        out.title.clear(); out.artist.clear(); out.source.clear(); out.art.reset();
                        out.playing = false;
                        if (session) {
                            out.source=session.SourceAppUserModelId();
                            properties = session.MediaPropertiesChanged(winrt::auto_revoke,event(MediaCommand::refresh));
                            playback = session.PlaybackInfoChanged(winrt::auto_revoke,event(MediaCommand::playback));
                        }
                    }
                    out.session = static_cast<bool>(session);
                    if (session) {
                        if (cmd == MediaCommand::previous) result(session.TrySkipPreviousAsync());
                        if (cmd == MediaCommand::toggle) result(session.TryTogglePlayPauseAsync());
                        if (cmd == MediaCommand::next) result(session.TrySkipNextAsync());
                        if (changed || cmd == MediaCommand::refresh) {
                            auto info = result(session.TryGetMediaPropertiesAsync());
                            out.title = info.Title(); out.artist = info.Artist();
                            out.art.reset();
                            try {out.art=artwork(info.Thumbnail());} catch (const winrt::hresult_error&) {}
                        }
                        auto info = session.GetPlaybackInfo();
                        out.playing=info && info.PlaybackStatus()==PlaybackStatus::Playing;
                    }
                }
            } catch (...) {
                if (cmd == MediaCommand::volume) out.volume = -1;
            }
            { std::lock_guard guard(s->lock); if (s->stop) break; s->last = out; }
            PostMessageW(s->host,msgMedia,0,0);
        }
    } catch (...) { /* Audio services can be unavailable in remote sessions. */ }
}
