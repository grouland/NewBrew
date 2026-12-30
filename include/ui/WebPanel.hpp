#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include <app/QrCode.hpp>
#include <net/WebServer.hpp>
#include <ui/DetailsMetadata.hpp>
#include <ui/DiscoverTab.hpp>
#include <ui/LibraryStore.hpp>
#include <ui/Screen.hpp>

namespace pinx::ui {

// The app in a browser of the local network: the stores, the queue and a new version sent
// from a computer. Off by default. Whoever does not know the PIN gets nothing.
//
// The server has its own thread; what belongs to the interface is only touched by Tick(),
// which runs what the server asks for between two frames.
class WebPanel {
    public:
        explicit WebPanel(const Services &sv) : sv_(sv) {}
        ~WebPanel() { Stop(); }

        void Follow();   // the settings: when the app opens, and when they change
        void Tick();     // every frame, on any screen
        void Stop();     // call before the sockets close
        void NewPin();   // who was in has to type it again; the settings are not saved here

        struct View {
            enum class State { Off, Starting, NoNetwork, On } state = State::Off;
            std::string address, pin;            // "http://192.168.1.13:8080"
            std::optional<pinx::app::QrCode> code;  // opens the page already inside
        };
        const View &Get() const { return view_; }
        bool Used() const;      // a browser is looking at it now
        bool Reachable() const { return server_.Running() && server_.Address() != 0; }  // or one may come
        // Another version takes the place of this one, so leave: one that was sent, or the one
        // found by the updater.
        enum class Leave { No, Sent, Found };
        Leave TakeRestart();
        EntryRef TakeLaunch();  // something installed that was asked to start

    private:
        using Request  = pinx::net::WebRequest;
        using Response = pinx::net::WebResponse;

        Services             sv_;
        pinx::net::WebServer server_;
        View                 view_;
        int                  frames_ = 0;
        std::atomic<double>  used_{-1000};
        double               restart_at_ = 0;
        Leave                restart_to_ = Leave::Sent;
        std::atomic<bool>    restarting_{false};  // nothing else is received
        EntryRef             launch_;
        double               launch_at_ = 0;

        // What the server asks of the interface.
        struct Task { std::function<void()> run; bool done = false; };
        std::mutex              tasks_mtx_;
        std::condition_variable tasks_cv_;
        std::list<Task *>       tasks_;
        bool                    leaving_ = false;
        bool OnUi(std::function<void()> run);  // false: it did not answer in time

        std::mutex  mtx_;        // of what follows, written by the interface
        std::string pin_, key_, language_;

        // From here on, only the thread of the server.
        int    wrong_ = 0;
        double locked_until_ = 0;
        std::string locked_for_;  // the key of then: a new PIN starts again
        bool   deaf_ = false;     // the interface did not answer the last time
        std::string sent_version_;
        std::shared_ptr<bool> receiving_;
        struct Shelf {
            std::uint32_t revision = 0;
            std::vector<EntryRef> all, items;  // as the catalog has them, and by name
            std::unordered_map<std::string, EntryRef> by_id;
        };
        std::array<Shelf, kSourceCount> shelves_;
        std::uint32_t shelves_at_ = 0;  // changes with any of them
        TitleKinds    kinds_;
        std::optional<Showcase> showcase_;
        std::string             showcase_of_;
        std::unordered_map<std::string, std::string> icons_;  // of what is installed, by what the browser gets
        // The item last asked for, looked up elsewhere as Details does.
        std::unique_ptr<DetailsMetadata>    lookup_;
        std::optional<DetailMetadataResult> found_;
        std::string                         found_of_;
        double                              found_at_ = 0;
        SpaceInfo space_[2];
        double    space_at_ = -1000;

        Response Answer(const Request &r);
        std::unique_ptr<pinx::net::WebServer::Sink> Receive(const Request &r);
        bool     Trusted(const Request &r);  // the host is the console, and not a name that leads to it
        bool     Inside(const Request &r);
        Response Login(const Request &r);
        Response Texts();
        Response State();
        Response Items(const Request &r);
        Response Item(const Request &r);
        Response Discover(const Request &r);
        Response Filters(const Request &r);
        Response Search(const Request &r);
        Response Library();
        Response Icon(const Request &r);
        Response Updates();
        Response Files();
        Response Settings();
        Response Add(const Request &r);
        Response Queue(const Request &r);
        Response DoLibrary(const Request &r);
        Response DoUpdates(const Request &r);
        Response DoFile(const Request &r);
        Response DoSettings(const Request &r);
        Response Store(const Request &r);     // one of them, for the form of the page
        Response StoreTry(const Request &r);  // what came of trying it
        Response DoStore(const Request &r);
        Response Log(const Request &r);
        Response Restart(const Request &r);
        Response Version();                    // what the release found says
        Response DoVersion(const Request &r);  // the button of Settings > Update
        Response LeaveFor(Leave to, bool anyway, const std::function<bool()> &can);
        bool     Refresh();  // the shelves; false: the interface did not answer
        EntryRef Find(const std::string &id) const;
        std::string Picture(const Entry &e);
        nlohmann::json Card(const Entry &e, const std::string &badge = "");
        nlohmann::json Moving(const TransferRef &t);
        // One item for each of |list|; false: the interface did not answer.
        bool     Badges(const std::vector<EntryRef> &list, std::vector<std::string> &out);
        const SpaceInfo &Space(bool nand);
};

}
