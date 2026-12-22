#include <ui/TransferQueue.hpp>

#include <algorithm>
#include <sys/stat.h>

namespace pinx::ui {
namespace {

using IState = pinx::install::InstallManager::State;
using DState = pinx::download::DownloadManager::State;

double Now() {
    return static_cast<double>(armTicksToNs(armGetSystemTick())) / 1e9;
}

}

void TransferQueue::Add(const EntryRef &entry) {
    if(const TransferRef old = Find(entry->url)) {
        if(old->Pending()) return;
        items_.erase(std::find(items_.begin(), items_.end(), old));
    }
    auto t = std::make_shared<Transfer>();
    t->entry   = entry;
    t->install = entry->is_installable;
    t->to_nand = t->install && config_->install_to_nand;
    items_.push_back(std::move(t));
}

void TransferQueue::Cancel(const TransferRef &t) {
    if(t->state == Transfer::State::Waiting) {
        items_.erase(std::find(items_.begin(), items_.end(), t));
    } else if(t->state == Transfer::State::Active && !t->verifying) {
        t->cancel_requested = true;
        if(t->install) installer_->cancel();
        else downloader_->cancel();
    }
}

void TransferQueue::CancelAll() {
    std::erase_if(items_, [](const TransferRef &t) { return t->state == Transfer::State::Waiting; });
    for(const auto &t : Active()) Cancel(t);
}

TransferRef TransferQueue::Find(const std::string &url) const {
    for(auto it = items_.rbegin(); it != items_.rend(); ++it)
        if((*it)->entry->url == url) return *it;
    return nullptr;
}

std::vector<TransferRef> TransferQueue::With(std::initializer_list<Transfer::State> states) const {
    std::vector<TransferRef> out;
    for(const auto &t : items_)
        if(std::find(states.begin(), states.end(), t->state) != states.end()) out.push_back(t);
    return out;
}

std::vector<TransferRef> TransferQueue::Active() const {
    std::vector<TransferRef> out;
    for(const auto &lane : lanes_) if(lane.item) out.push_back(lane.item);
    return out;
}

std::size_t TransferQueue::PendingCount() const {
    return static_cast<std::size_t>(std::count_if(items_.begin(), items_.end(), [](const TransferRef &t) { return t->Pending(); }));
}

void TransferQueue::Tick() {
    for(std::size_t i = 0; i < lanes_.size(); ++i) {
        const bool install = i == 0;
        if(lanes_[i].item) Poll(lanes_[i], install);
        if(!lanes_[i].item) StartNext(lanes_[i], install);
    }
}

void TransferQueue::StartNext(Lane &lane, bool install) {
    const auto it = std::find_if(items_.begin(), items_.end(), [&](const TransferRef &t) {
        return t->state == Transfer::State::Waiting && t->install == install;
    });
    if(it == items_.end()) return;
    const TransferRef t = *it;
    const Entry &e = *t->entry;

    if(install) {
        pinx::install::InstallManager::StreamRequest req;
        req.url                            = e.url;
        req.display_name                   = e.name;
        req.http_opts.verify_tls           = false;
        req.http_opts.connect_timeout_ms   = 8000;
        req.install_config.dest_storage_id = t->to_nand ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard;
        req.install_config.ignore_req_fw   = true;
        req.install_config.reinstall_ncas  = false;
        installer_->enqueueStream(req);
    } else {
        mkdir("sdmc:/switch/PortNX/downloads", 0777);
        pinx::download::DownloadManager::Request req;
        req.url             = e.url;
        req.name            = e.name;
        req.dest_path       = "sdmc:/switch/PortNX/downloads/" + e.filename;
        req.expected_size   = e.size_authoritative ? e.size : 0;
        req.expected_sha256 = e.sha256;
        req.verify_tls      = false;
        // The previous worker may still be closing: tried again next frame.
        if(!downloader_->start(req)) return;
    }

    t->state = Transfer::State::Active;
    lane = Lane{};
    lane.item = t;
    lane.started = lane.last_byte = Now();
}

void TransferQueue::Poll(Lane &lane, bool install) {
    Transfer &t = *lane.item;
    if(install) {
        const auto s = installer_->snapshot();
        t.done  = s.bytes_done;
        t.total = s.bytes_total;
        // Done/Failed is published before the worker lets go of the job;
        // |active_url| empties last.
        const bool over = (s.state == IState::Done || s.state == IState::Failed) && s.active_url.empty();
        if(over) {
            t.warning = s.warning;
            t.error   = s.state == IState::Failed ? s.error : std::string();
            Finish(lane, s.state == IState::Done ? Transfer::State::Done
                         : t.cancel_requested    ? Transfer::State::Canceled
                                                 : Transfer::State::Failed);
            return;
        }
    } else {
        const auto s = downloader_->snapshot();
        t.done      = s.done;
        t.total     = s.total;
        t.verifying = s.state == DState::Verifying;
        if(s.state == DState::Done || s.state == DState::Failed || s.state == DState::Canceled) {
            t.error = s.error;
            Finish(lane, s.state == DState::Done       ? Transfer::State::Done
                         : s.state == DState::Canceled ? Transfer::State::Canceled
                                                       : Transfer::State::Failed);
            return;
        }
    }
    Measure(lane);
}

void TransferQueue::Finish(Lane &lane, Transfer::State state) {
    lane.item->state = state;
    // Most recent last, so the lists follow the order things ended.
    const auto it = std::find(items_.begin(), items_.end(), lane.item);
    if(it != items_.end()) std::rotate(it, it + 1, items_.end());
    lane = Lane{};
}

void TransferQueue::Measure(Lane &lane) {
    const double now = Now();
    if(now < lane.next_sample) return;
    lane.next_sample = now + 0.5;

    Transfer &t = *lane.item;
    if(lane.samples.empty() || t.done < lane.samples.back().bytes) {
        // First sample, or the counter restarted (a resumed download jumps).
        lane.samples.clear();
        lane.first_bytes = t.done;
        lane.started     = now;
    } else if(t.done > lane.samples.back().bytes) {
        lane.last_byte = now;
    }
    lane.samples.push_back({now, t.done});
    while(lane.samples.size() > 2 && now - lane.samples.front().t > 5.0) lane.samples.pop_front();

    const double span = now - lane.samples.front().t;
    t.speed   = span > 0 ? static_cast<double>(t.done - lane.samples.front().bytes) / span : 0;
    t.peak    = std::max(t.peak, t.speed);
    const double elapsed = now - lane.started;
    t.average = elapsed > 0 ? static_cast<double>(t.done - lane.first_bytes) / elapsed : 0;
    // With every byte in, the installer still registers the content: not a stall.
    t.stalled = now - lane.last_byte > 10.0 && !(t.total > 0 && t.done >= t.total);
    t.seconds_left = (elapsed >= 3.0 && t.total > t.done && t.speed > 1024)
        ? static_cast<double>(t.total - t.done) / t.speed : -1;
}

}
