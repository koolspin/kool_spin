// SPDX-License-Identifier: GPL-3.0-or-later

#include "backend.h"

#include <ks/client/command.h>
#include <ks/client/controls.h>
#include <ks/client/session.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/state.h>
#include <ks/ui/window.h>
#include <ks/ui_model/controls.h>
#include <ks/ui_model/decks.h>
#include <ks/ui_model/frame_stats.h>
#include <ks/ui_model/overview.h>
#include <ks/ui_model/playhead.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/text.h>
#include <ks/ui_model/waveform.h>

#include "analyst.h"
#include "connector.h"
#include "deck.h"
#include "mixer.h"
#include "raise.h"
#include "waveforms.h"

#include <QEvent>
#include <QObject>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QScreen>
#include <QString>
#include <QThread>
#include <QTimer>
#include <Qt>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>

namespace ks::ui {

namespace {

/// How often the state is read while the window isn't drawn: out of sight, or
/// behind a locked screen.
constexpr std::chrono::milliseconds kIdleRefresh{100};
/// How long kool_spin has to stop, once the window is closed (requirement 27).
constexpr std::chrono::seconds kStopWait{5};

/// How long after a frame is drawn it's on the screen, in refresh intervals,
/// as filmed on each platform (specs/waveforms/spec.md requirement 5).
#ifdef __APPLE__
constexpr int kDisplayDelay = 6;
#else
constexpr int kDisplayDelay = 2;
#endif

} // namespace

Backend::Backend(QObject* parent)
    : QObject{parent}, mixer_{std::make_unique<Mixer>(sender_, this).release()},
      main_meter_{std::make_unique<LevelMeter>(this).release()} {
    QObject::connect(mixer_, &Mixer::worked, this, &Backend::show);
    for (std::uint32_t i = 0; i < ipc::kStateDecks; ++i) {
        // The Backend, their parent, deletes them.
        decks_.append(std::make_unique<Deck>(i, sender_, this).release());
        QObject::connect(decks_.constLast(), &Deck::worked, this, &Backend::show);
        loading_.append(false);
    }
    session_line_ = QString::fromStdString(line_.text(ui_model::Clock::now()));
    idle_.setInterval(kIdleRefresh);
    QObject::connect(&idle_, &QTimer::timeout, this, [this] {
        if (ui_model::Clock::now() - refreshed_ >= kIdleRefresh) {
            work();
        }
    });
}

Backend::~Backend() {
    thread_.quit();
    analysis_thread_.quit();
    thread_.wait();
    analysis_thread_.wait();
}

void Backend::follow(QQuickWindow& window, WindowEvents events, WindowOptions options) {
    if (active()) {
        return;
    }
    window_ = &window;
    events_ = std::move(events);
    options_ = options;
    if (options_.frame_stats) {
        // On the thread that draws, as the frame reaches the display.
        QObject::connect(
            &window, &QQuickWindow::frameSwapped, this,
            [this] {
                QMetaObject::invokeMethod(
                    this, [this, when = ui_model::HostClock::now()] { count_frame(when); },
                    Qt::QueuedConnection);
            },
            Qt::DirectConnection);
        window.installEventFilter(this);
    }
    idle_.start();
    Q_EMIT active_changed();
}

void Backend::start(QQuickWindow& window, const std::filesystem::path& runtime_dir,
                    WindowEvents events, WindowOptions options) {
    if (active()) {
        return;
    }
    follow(window, std::move(events), options);
    connector_ = std::make_unique<Connector>(runtime_dir).release();
    connector_->moveToThread(&thread_);
    QObject::connect(&thread_, &QThread::finished, connector_, &QObject::deleteLater);
    QObject::connect(&thread_, &QThread::started, connector_, &Connector::connect_now);
    QObject::connect(connector_, &Connector::connected, this, &Backend::on_connected);
    QObject::connect(connector_, &Connector::lost, this, &Backend::on_lost);
    QObject::connect(connector_, &Connector::files_changed, this, &Backend::on_files);
    QObject::connect(connector_, &Connector::load_ended, this, &Backend::on_load_ended);
    QObject::connect(connector_, &Connector::show_asked, this, &Backend::on_show);
    QObject::connect(connector_, &Connector::stopped, this, &Backend::finish);
    QObject::connect(connector_, &Connector::warned, this,
                     [this](const QString& line) { log(line.toStdString()); });
    QObject::connect(connector_, &Connector::refused, this, [this](const QString& why) {
        log(why.toStdString());
        finish();
    });
    // From this thread's event loop, which a hung window doesn't run
    // (requirement 21).
    QObject::connect(connector_, &Connector::pinged, this, [this](quint32 id) {
        QMetaObject::invokeMethod(connector_, &Connector::answer_ping, id);
    });
    QObject::connect(connector_, &Connector::stop_asked, this, [this](quint32 id) {
        QMetaObject::invokeMethod(connector_, &Connector::answer_stop, id);
    });
    analyst_ = std::make_unique<Analyst>(runtime_dir).release();
    analyst_->moveToThread(&analysis_thread_);
    QObject::connect(&analysis_thread_, &QThread::finished, analyst_, &QObject::deleteLater);
    QObject::connect(analyst_, &Analyst::found, this, &Backend::on_waveform);
    QObject::connect(analyst_, &Analyst::failed, this, &Backend::on_no_waveform);
    analysis_thread_.setObjectName(QStringLiteral("analyses"));
    analysis_thread_.start();
    thread_.setObjectName(QStringLiteral("session"));
    thread_.start();
}

void Backend::analyze_files() {
    if (analyst_ != nullptr) {
        QMetaObject::invokeMethod(analyst_, &Analyst::set_files, on_decks_);
    }
}

void Backend::on_connected(const std::shared_ptr<client::Controls>& controls) {
    controls_ = controls;
    sender_.use(controls);
    for (Deck* const deck : std::as_const(decks_)) {
        deck->start_over();
    }
    mixer_->start_over();
    main_meter_->lose();
    snapshot_ = {};
    files_.clear();
    // Another kool_spin numbers its tracks afresh, so one on deck 3 or 4 is new
    // there, whatever its ID.
    ui_model::DecksShown shown = decks_shown_;
    shown.update(snapshot_.decks);
    set_decks_shown(shown);
    on_decks_ = {};
    waveforms_.clear();
    analyze_files();
    loading_.fill(false);
    has_files_ = false;
    has_state_ = false;
    logged_ = false;
    line_.set_link(ui_model::Link::Connected);
    refresh();
}

void Backend::on_lost() {
    line_.set_link(ui_model::Link::Lost);
    loading_.fill(false);
    if (closing_) {
        finish();
        return;
    }
    refresh();
}

void Backend::on_files(const ipc::msg::DeckFiles& files) {
    files_.update(files);
    on_decks_ = files;
    has_files_ = true;
    analyze_files();
    refresh();
}

void Backend::on_waveform(quint64 track_id,
                          const std::shared_ptr<const ui_model::TrackWaveform>& waveform) {
    waveforms_.insert_or_assign(track_id, waveform);
    refresh();
}

void Backend::on_no_waveform(quint64 track_id, const QString& why) {
    waveforms_.insert_or_assign(track_id,
                                std::unexpected{QStringLiteral("No waveform: %1").arg(why)});
    refresh();
}

std::expected<std::shared_ptr<const ui_model::TrackWaveform>, QString>
Backend::waveform_of(const client::DeckInfo& deck) const {
    // Without its file's name, it's not known to be analyzed either.
    if (!deck.loaded || !files_.path(deck.track_id)) {
        return nullptr;
    }
    const auto found = waveforms_.find(deck.track_id);
    if (found == waveforms_.end()) {
        return std::unexpected{QString::fromUtf8(ui_model::kAnalyzing)};
    }
    if (found->second && !ui_model::fits(**found->second, deck)) {
        return std::unexpected{QString::fromUtf8(ui_model::kChangedFile)};
    }
    return found->second;
}

void Backend::draw_frame(Waveforms* waveforms) {
    work();
    if (window_ == nullptr || waveforms == nullptr) {
        return;
    }
    if (!has_graphics_ && window_->isSceneGraphInitialized()) {
        has_graphics_ = true;
        QObject::connect(waveforms, &Waveforms::failed, this, [this](const QString& why) {
            cannot_draw(QStringLiteral("The waveforms can't be drawn: %1").arg(why));
        });
        if (window_->rendererInterface()->graphicsApi() == QSGRendererInterface::Software) {
            cannot_draw(QString::fromUtf8(ui_model::kNoGraphics));
        }
    }
    using std::chrono::nanoseconds;
    const nanoseconds interval = refresh_interval();
    const nanoseconds delay =
        options_.display_delay ? nanoseconds{*options_.display_delay} : kDisplayDelay * interval;
    const ui_model::HostClock::time_point shown =
        frame_clock_.next(ui_model::HostClock::now(), interval, delay);
    WaveformRows rows;
    const double pixels = waveforms->pixels();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        Deck* const shown_deck = decks_[static_cast<qsizetype>(i)];
        const client::DeckInfo deck = shown_deck->in_row(std::span{snapshot_.decks}[i]);
        std::shared_ptr<const ui_model::TrackWaveform> waveform =
            waveform_of(deck).value_or(nullptr);
        const std::optional<double> position = std::span{playheads_}[i].advance(deck, shown);
        // With the row, from the same position, or it would swim against it.
        std::optional<double> cue = ui_model::cue_x(deck, position, waveforms->span(), pixels);
        if (cue) {
            *cue *= waveforms->width() / pixels;
        }
        shown_deck->update_row_cue(cue);
        std::span{rows}[i] = {
            .view = ui_model::row_view(deck, position, waveform.get(), waveforms->span(), pixels),
            .waveform = std::move(waveform)};
    }
    waveforms->set_rows(std::move(rows));
}

std::chrono::nanoseconds Backend::refresh_interval() const {
    const QScreen* const screen = window_ == nullptr ? nullptr : window_->screen();
    const double refreshes = screen == nullptr ? 0.0 : screen->refreshRate();
    return std::chrono::nanoseconds{refreshes >= 1.0 ? std::llround(1e9 / refreshes) : 0};
}

void Backend::count_frame(ui_model::HostClock::time_point when) {
    // While nothing plays, or the window is out of sight, nothing has to be
    // drawn.
    const bool moving = window_ != nullptr && window_->isExposed() &&
                        std::ranges::any_of(snapshot_.decks, [](const client::DeckInfo& deck) {
                            return deck.playing && !deck.waiting;
                        });
    if (const std::optional<std::string> line =
            frame_stats_.add(when, refresh_interval(), moving)) {
        log(*line);
    }
}

bool Backend::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Expose && window_ != nullptr && !window_->isExposed()) {
        frame_stats_.hidden();
    }
    return QObject::eventFilter(watched, event);
}

void Backend::forget_waveforms() {
    std::erase_if(waveforms_, [this](const auto& entry) {
        const auto is_it = [track_id = entry.first](const auto& deck) {
            return deck.track_id == track_id;
        };
        return std::ranges::none_of(on_decks_.decks, is_it) &&
               std::ranges::none_of(snapshot_.decks, is_it);
    });
}

void Backend::cannot_draw(const QString& why) {
    log(why.toStdString());
    waveforms_text_ = why;
    Q_EMIT changed();
}

void Backend::on_load_ended(quint32 deck, const QString& error) {
    loading_[deck] = false;
    if (!error.isEmpty()) {
        line_.request_failed(
            std::format("Can't load on deck {}: {}", deck + 1, error.toStdString()));
    }
    refresh();
}

void Backend::on_show(quint32 id, const QString& token) {
    if (window_ != nullptr && !closing_) {
        raise_window(*window_, token);
    }
    QMetaObject::invokeMethod(connector_, &Connector::answer_show, id);
}

void Backend::refresh() {
    refresh_and(false);
}

void Backend::work() {
    refresh_and(true);
}

void Backend::refresh_and(bool send) {
    if (!active() || finished_) {
        return;
    }
    read_state();
    if (send && can_send(refreshed_)) {
        for (Deck* const deck : std::as_const(decks_)) {
            deck->send_waiting();
        }
        mixer_->send_waiting();
    }
    forget_waveforms();
    if (!logged_ && has_files_ && has_state_ && snapshot_.engine.heartbeat != 0) {
        logged_ = true;
        for (const std::string& line : ui_model::showing_lines(snapshot_, files_)) {
            log(line);
        }
    }
    show();
}

void Backend::read_state() {
    const ui_model::Clock::time_point now = ui_model::Clock::now();
    refreshed_ = now;
    if (controls_) {
        // Whole, or else the blocks may be from different moments: the status
        // could say that a command has been read which a deck doesn't show yet.
        if (controls_->read(snapshot_)) {
            has_state_ = true;
            const std::optional<std::uint32_t> slot = controls_->slot();
            const std::uint64_t read = slot ? std::span{snapshot_.clients}[*slot].last_sequence : 0;
            qsizetype index = 0;
            for (const client::DeckInfo& deck : snapshot_.decks) {
                decks_[index]->follow(deck, read, now);
                ++index;
            }
            mixer_->follow(snapshot_, read, now);
            main_meter_->follow(snapshot_.meters, now);
            ui_model::DecksShown shown = decks_shown_;
            shown.update(snapshot_.decks);
            set_decks_shown(shown);
        }
        line_.beat(snapshot_.engine.heartbeat, now);
    }
    // It needs no ring.
    if (!line_.engine_alive(now)) {
        main_meter_->lose();
    }
    if (!can_send(now)) {
        for (Deck* const deck : std::as_const(decks_)) {
            deck->lose();
        }
        mixer_->lose();
    }
}

bool Backend::can_send(ui_model::Clock::time_point now) const {
    return controls_ && controls_->has_ring() && line_.engine_alive(now);
}

void Backend::show() {
    show_again_ = true;
    if (showing_) {
        return;
    }
    showing_ = true;
    while (show_again_) {
        show_again_ = false;
        show_once();
    }
    showing_ = false;
}

void Backend::show_once() {
    const ui_model::Clock::time_point now = ui_model::Clock::now();
    const bool connected = line_.link() == ui_model::Link::Connected;
    const bool sends = can_send(now);
    qsizetype index = 0;
    for (const client::DeckInfo& deck : snapshot_.decks) {
        decks_[index]->update(ui_model::deck_text(deck, files_), ui_model::time_left_text(deck),
                              connected && !loading_[index], sends && deck.loaded);
        const auto waveform = waveform_of(deck);
        decks_[index]->update_waveform(QString::fromStdString(ui_model::tempo_text(
                                           waveform.value_or(nullptr).get(), deck.rate)),
                                       waveform.error_or(QString{}));
        decks_[index]->update_track(waveform.value_or(nullptr));
        ++index;
    }
    mixer_->update(sends);
    main_meter_->update(now);
    QString line = QString::fromStdString(line_.text(now));
    QString output = QString::fromStdString(ui_model::output_text(snapshot_.engine));
    if (line != session_line_ || output != output_) {
        session_line_ = std::move(line);
        output_ = std::move(output);
        Q_EMIT changed();
    }
}

void Backend::load(int deck, const QString& path) {
    if (deck < 0 || deck >= decks_.size() || !decks_[deck]->can_load()) {
        return;
    }
    line_.request_sent();
    if (connector_ == nullptr) {
        line_.request_failed("This session can't load anything");
    } else if (path.startsWith(QLatin1Char{'/'})) {
        loading_[deck] = true;
        QMetaObject::invokeMethod(connector_, &Connector::load, static_cast<quint32>(deck), path);
    } else {
        line_.request_failed(
            std::format("Can't load on deck {}: it needs the file's full path", deck + 1));
    }
    show();
}

void Backend::show_decks(int count) {
    ui_model::DecksShown shown = decks_shown_;
    shown.show(count);
    set_decks_shown(shown);
}

void Backend::set_decks_shown(const ui_model::DecksShown& next) {
    const bool differs =
        next.count() != decks_shown_.count() || next.can_show_two() != decks_shown_.can_show_two();
    decks_shown_ = next;
    if (differs) {
        Q_EMIT decks_shown_changed();
    }
}

ui_model::CloseDecision Backend::decide() const {
    return ui_model::close_decision(line_.link(), line_.engine_alive(ui_model::Clock::now()),
                                    snapshot_);
}

bool Backend::close() {
    if (closing_) {
        return false;
    }
    refresh();
    const ui_model::CloseDecision decision = decide();
    if (decision.ask) {
        return true;
    }
    close_as(decision.then);
    return false;
}

void Backend::close_confirmed() {
    if (!closing_) {
        close_as(decide().then);
    }
}

void Backend::close_as(ui_model::Closing closing) {
    closing_ = true;
    if (window_ != nullptr) {
        window_->hide();
    }
    switch (closing) {
    case ui_model::Closing::StopSession:
        if (connector_ == nullptr) {
            break;
        }
        QMetaObject::invokeMethod(connector_, &Connector::stop_session);
        QTimer::singleShot(kStopWait, this, &Backend::finish);
        return;
    case ui_model::Closing::PauseDecks:
        for (std::uint32_t deck = 0; controls_ && deck < ipc::kStateDecks; ++deck) {
            // A full ring can't be helped: the window goes anyway.
            std::ignore = controls_->send(client::set_playing(deck, false));
        }
        break;
    case ui_model::Closing::Quit:
        break;
    }
    finish();
}

void Backend::finish() {
    if (std::exchange(finished_, true)) {
        return;
    }
    closing_ = true;
    idle_.stop();
    if (events_.finished) {
        events_.finished();
    }
}

void Backend::log(const std::string& line) const {
    if (events_.log) {
        events_.log(line);
    }
}

} // namespace ks::ui
