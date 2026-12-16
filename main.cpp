#include <Fields.h>
#include <QtNetwork>
#include <Interactions.h>
#include <QtWidgets>
#include <RtMidi.h>
#include <cmath>
#include <pxs/FilterEditor.h>
#include <pxs/Midi.h>
#include <pxs/Status.h>
#include <pxs/Theme.h>
#include <pxs/core/app/app.h>
#include <pxs/core/osc/codec.h>
namespace osc = pxs::core::osc;
namespace midi = pxs::midi;
namespace msg = pxs::core::midi;
namespace pf = pxs::core::filter;
namespace tree = pxs::core::tree;
using FilterChain = pxs::filterview::FilterChain;

std::vector<pf::StageView> views(const FilterChain &chain) {
  std::vector<pf::StageView> result;
  for (const auto &f : chain)
    result.push_back({f.kind, f.enabled, f.a, f.b, f.c, f.d, f.op, &f.curve});
  return result;
}
// A chain with a filter that remembers or takes time follows the note as a
// signal (velocity while held, then 0). Any other maps each hit on its own.
bool timed(const FilterChain &chain) {
  return std::any_of(chain.begin(), chain.end(), [](const auto &f) {
    switch (f.kind) {
    case pf::Kind::Remap:
    case pf::Kind::Curve:
    case pf::Kind::Clamp:
    case pf::Kind::Math:
    case pf::Kind::Steps:
    case pf::Kind::Threshold:
      return false;
    default:
      return f.enabled;
    }
  });
}
int midiValue(double level) {
  return std::clamp(int(std::lround(level * 127)), 0, 127);
}
// Velocity 1..127 through an instant chain. 0 means the hit is dropped.
int filtered(const FilterChain &chain, int velocity,
             std::vector<double> *afterEach = nullptr) {
  pf::Chain run;
  run.input(velocity / 127.);
  double out = run.step(views(chain), 0).value_or(velocity / 127.);
  if (afterEach)
    *afterEach = run.stageOutputs();
  return midiValue(out);
}
// A change to the document, kept as the whole project before and after.
class Change : public QUndoCommand {
  QByteArray before, after;
  std::function<void(const QByteArray &)> restore;
  bool applied = false;

public:
  Change(QByteArray before, QByteArray after,
         std::function<void(const QByteArray &)> restore)
      : before(std::move(before)), after(std::move(after)),
        restore(std::move(restore)) {}
  void undo() override { restore(before); }
  void redo() override {
    if (std::exchange(applied, true)) // pushing: the window already shows it
      restore(after);
  }
};
// [note in, OSC address, note out, MIDI channel, filters, input channel]
// Channel 0 and input channel -1 follow the general setting.
bool validRows(const QJsonValue &value) {
  auto rows = value.toArray();
  if (!value.isArray() || rows.size() > 512)
    return false;
  auto within = [](const QJsonValue &v, int max) {
    return v.toInt(-1) >= 0 && v.toInt(-1) <= max;
  };
  for (auto row : rows) {
    auto a = row.toArray();
    if (a.size() < 3 || a.size() > 6 || !within(a.at(0), 127) ||
        !a.at(1).toString().startsWith('/') || !within(a.at(2), 127) ||
        (a.size() > 3 && !within(a.at(3), 16)) ||
        (a.size() > 4 && !a.at(4).isArray()) ||
        (a.size() > 5 && a.at(5).toInt(-2) != -1 && !within(a.at(5), 16)))
      return false;
  }
  return true;
}

QSpinBox *number(int value, int min = 0, int max = 127) {
  auto s = new pxs::IntBox;
  s->setRange(min, max);
  s->setValue(value);
  pxs::setRole(s, "field");
  s->setFixedHeight(28);
  s->setMinimumWidth(max > 127 ? 80 : 60);
  s->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  s->setAlignment(Qt::AlignCenter);
  return s;
}
QJsonArray defaults() {
  QJsonArray rows;
  int notes[] = {36, 38, 40, 48, 50, 45, 47, 43,
                 58, 44, 46, 49, 55, 51, 53, 59};
  QStringList names =
      QString("kick snare snare_rim tom tom_rim tom_med tom_med_rim tom_bass "
              "tom_bass_rim hit hat crash crash_rim ride ride_rim ride_bell")
          .split(' ');
  for (int i = 0; i < 16; ++i)
    rows.append(QJsonArray{notes[i], "/" + names[i], notes[i]});
  return rows;
}
struct Pad {
  QSpinBox *in, *out;
  QLineEdit *path;
  QProgressBar *meter;
  QComboBox *midiChannel = new QComboBox;
  QSet<int> held;
  int last = -1;
  FilterChain filters;
  QPushButton *filterButton = nullptr;
  bool sounding = false, blocked = false;
  // A timed chain at work.
  pf::Chain runtime;
  bool running = false, wasTimed = false;
  int level = 0; // the last value it gave
  int releaseVelocity = 0;
  QComboBox *inChannel = nullptr; // Global, then 0 to 16
  int input(int fallback) const {
    int selected = inChannel->currentIndex();
    return selected > 0 ? selected - 1 : fallback;
  }
  int channel(int fallback) const {
    int selected = midiChannel->currentIndex();
    return selected > 0 ? selected : fallback;
  }
};
class Bridge : public QWidget {
  QUdpSocket input, output;
  QSpinBox *port = number(3002, 1, 65535), *channel = number(9, 0, 16),
           *dest = number(1234, 1, 65535), *mch = number(10, 1, 16);
  QLineEdit *address = new QLineEdit("/OSCNOTEON"),
            *host = new QLineEdit("127.0.0.1");
  QComboBox *mode = new QComboBox, *device = new QComboBox;
  QCheckBox *repeats = new QCheckBox("Filtrer les répétitions (change)");
  pxs::filterview::FilterEditor *editor = new pxs::filterview::FilterEditor;
  QComboBox *presetList = new QComboBox;
  QString preset;
  // The project file is pxs-core's: declared values and presets. Its network
  // side is never started.
  pxs::core::app::App doc{"Midi-Osc"};
  pxs::core::app::Text *docRows, *docAddress, *docHost, *docDevice, *docPreset;
  pxs::core::app::Number *docChannel, *docMch, *docPort, *docDest, *docMode;
  pxs::core::app::Switch *docRepeats;
  QString projectFile;
  QByteArray savedProject;
  QTimer voices, settle;
  QElapsedTimer voiceClock;
  QUndoStack history;
  QByteArray recorded; // the document as the last history step left it
  bool restoring = true;
  QLabel *state = pxs::pill(""), *info = new QLabel;
  QTableWidget *table = new QTableWidget(0, 8);
  QVector<Pad> pads;
  std::unique_ptr<midi::Output> cable;
  QSet<int> active;
  int learning = -1;
  bool testMode;
  QSettings settings{"PixelStereo", "DrumBridge"};
  void bind() {
    input.close();
    bool ok =
        input.bind(testMode ? QHostAddress::LocalHost : QHostAddress::AnyIPv4,
                   port->value(), QUdpSocket::DontShareAddress);
    state->setText(ok ? "●  UDP " + QString::number(port->value())
                      : "Port indisponible");
    pxs::setPillState(state, ok ? "ok" : "bad");
  }
  void silence() {
    if (cable)
      for (int k : std::as_const(active))
        cable->send(msg::noteOff(k / 128, k % 128));
    active.clear();
    for (auto &p : pads)
      p.held.clear();
    for (auto &p : pads) {
      p.meter->setValue(0);
      p.last = -1;
      p.sounding = p.blocked = false;
      stopVoice(p);
    }
  }
  // MIDI keeps track of its held notes; OSC is told 0 on each active address.
  void releaseAll() {
    if (!mode->currentIndex())
      for (auto &p : pads)
        if (p.sounding)
          send(p, 0);
    silence();
    voices.stop();
  }
  void stopVoice(Pad &p) {
    p.runtime.reset();
    p.running = false;
    p.level = 0;
  }
  void follow(Pad &p, double dt) {
    auto out = p.runtime.step(views(p.filters), dt);
    int v = out ? midiValue(*out) : 0;
    if (&p - pads.constData() == table->currentRow() && p.runtime.level())
      editor->setTrace(true, *p.runtime.level(), p.runtime.stageOutputs());
    if (v != p.level) {
      p.level = v;
      send(p, v, p.releaseVelocity, true);
    }
  }
  // One frame of every running chain.
  void pulse() {
    const double dt = voiceClock.isValid() ? voiceClock.restart() / 1000. : 0;
    if (!voiceClock.isValid())
      voiceClock.start();
    for (auto &p : pads)
      if (p.running)
        follow(p, dt);
  }
  void release() {
    active.clear();
    for (auto &p : pads)
      p.held.clear();
    cable.reset();
  }
  void connectMidi() {
    release();
    if (!mode->currentIndex())
      return;
    if (device->currentIndex() < 0) {
      info->setText("Aucune sortie MIDI disponible");
      return;
    }
    cable = std::make_unique<midi::Output>();
    std::string err;
    bool ok = device->currentData().toBool()
                  ? cable->openVirtual(
                        testMode ? "DrumBridgeTest" : "Midi<->Osc", &err)
                  : cable->open(device->currentText().toStdString(), &err);
    if (!ok) {
      cable.reset();
      info->setText("MIDI indisponible • " + QString::fromStdString(err));
    } else
      info->setText("MIDI • " + device->currentText());
  }
  void refresh() {
    QString name = device->currentText();
    QSignalBlocker guard(device);
    device->clear();
    if (midi::virtualPorts())
      device->addItem("Midi<->Osc (virtuel)", true);
    device->addItems(midi::qtNames(midi::outputNames()));
    if (device->findText(name) >= 0)
      device->setCurrentText(name);
  }
  static auto offMessage(int c, int n, int velocity) {
    auto bytes = msg::noteOff(c, n);
    bytes[2] = uint8_t(velocity);
    return bytes;
  }
  void hit(Pad &p, int v, int releaseVelocity = 0) {
    if (v && repeats->isChecked() && p.last == v)
      return;
    const int raw = v;
    if (timed(p.filters)) {
      pulse(); // bring every chain up to now before this event
      p.releaseVelocity = releaseVelocity;
      if (!p.running) {
        // Filters start from their first value: that is silence, not the hit.
        p.runtime.input(0);
        p.runtime.step(views(p.filters), 0);
      }
      p.runtime.input(v / 127.);
      p.running = true;
      follow(p, 0);
      voices.start();
      p.last = raw;
      return;
    }
    if (v) {
      bool shown = &p - pads.constData() == table->currentRow();
      std::vector<double> afterEach;
      v = filtered(p.filters, v, shown ? &afterEach : nullptr);
      if (shown)
        editor->setTrace(true, raw / 127., afterEach);
      p.blocked = !v;
      if (!v) {
        p.last = raw;
        info->setText(QString("Filtré   •   vélocité %1").arg(raw));
        return;
      }
    } else if (p.blocked && !p.sounding) {
      // The matching hit was dropped: there is nothing to release.
      p.blocked = false;
      p.last = 0;
      return;
    }
    if (send(p, v, releaseVelocity))
      p.last = raw;
  }
  // `continuous`: a new level of a note already sounding, not another hit.
  bool send(Pad &p, int v, int releaseVelocity = 0, bool continuous = false) {
    p.sounding = v > 0;
    p.meter->setValue(v);
    if (mode->currentIndex() == 0) {
      QHostAddress ip(host->text().trimmed() == "localhost"
                          ? "127.0.0.1"
                          : host->text().trimmed());
      QString a = p.path->text().trimmed();
      if (ip.isNull() || !a.startsWith('/') || a.contains(' ')) {
        info->setText("Vérifie l’IP et le chemin OSC");
        return false;
      }
      auto bytes = osc::encode({a.toStdString(), "i", {int32_t(v)}});
      if (output.writeDatagram(reinterpret_cast<const char *>(bytes.data()),
                               bytes.size(), ip, dest->value()) < 0) {
        info->setText(output.errorString());
        return false;
      }
      info->setText(QString("OSC   %1   %2").arg(a).arg(v));
    } else {
      if (!cable) {
        info->setText("Sortie MIDI indisponible");
        return false;
      }
      int n = p.out->value(), c = p.channel(mch->value()), k = 128 * c + n;
      if (v && continuous && !p.held.isEmpty()) {
        // A MIDI note has one velocity: its later levels are key pressure.
        for (int key : std::as_const(p.held)) {
          auto bytes = msg::noteOn(key / 128, key % 128, v);
          bytes[0] = uint8_t(0xa0 | (key / 128 - 1));
          cable->send(bytes);
        }
      } else if (v) {
        cable->send(msg::noteOn(c, n, v));
        active.insert(k);
        p.held.insert(k);
      } else {
        // A channel edit while held must not redirect the matching release.
        if (p.held.isEmpty())
          p.held.insert(k);
        for (int key : std::as_const(p.held)) {
          cable->send(offMessage(key / 128, key % 128, releaseVelocity));
          active.remove(key);
        }
        p.held.clear();
      }
      info->setText(QString("MIDI   %1   •   %2").arg(n).arg(v));
    }
    return true;
  }

  struct Event {
    int ms, n, v;
    int releaseVelocity = 0;
    int channel = -1; // -1: a take without channels, on the general one
  };
  int eventChannel(const Event &e) const {
    return e.channel < 0 ? channel->value() : e.channel;
  }
  QVector<Event> take, pending;
  enum Transport { Idle, Recording, Playing } transport = Idle;
  static constexpr int limit = 30000;
  int duration = 0, cursor = 0;
  QElapsedTimer clock;
  QCheckBox *loopPlayback = new QCheckBox("Boucle");
  qint64 cycleStart = 0;
  QTimer tick;
  QPushButton *rec = new QPushButton("● REC"),
              *play = new QPushButton("▶ Lecture"),
              *stop = new QPushButton("■ Stop");
  QProgressBar *progress = new QProgressBar;
  QPushButton *saveTake = new QPushButton("Sauver la prise…"),
              *openTake = new QPushButton("Ouvrir une prise…"),
              *exportMidi = new QPushButton("Exporter MIDI…");
  QLabel *fileName = new QLabel("Aucune prise");
  QString folder =
      QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) +
      "/DrumBridge/Recordings";
  bool unsaved = false;
  QString suggested(QString ext) {
    return QDir(folder).filePath(
        "Midi-Osc-" +
        QDateTime::currentDateTime().toString("yyyy-MM-dd_HH-mm-ss-zzz") + "." +
        ext);
  }
  QByteArray jsonTake() const {
    QJsonArray rows;
    for (auto e : take) {
      QJsonArray a{e.ms, e.n, e.v};
      if (e.releaseVelocity || e.channel >= 0)
        a.append(e.releaseVelocity);
      if (e.channel >= 0)
        a.append(e.channel);
      rows.append(a);
    }
    return QJsonDocument(QJsonObject{{"format", "DrumBridge.take"},
                                     {"durationMs", duration},
                                     {"events", rows}})
        .toJson(QJsonDocument::Compact);
  }
  QByteArray midiFile() const {
    // Format 0, 500 ticks per beat at 120 BPM gives one tick per ms.
    std::vector<std::pair<int, QByteArray>> notes; // time, MIDI message
    auto message = [&](int ms, int status, int c, int n, int v) {
      const char bytes[] = {char(status | (c - 1)), char(n), char(v)};
      notes.push_back({ms, QByteArray(bytes, 3)});
    };
    QVector<bool> matched(take.size());
    for (const auto &pad : pads) {
      const int c = pad.channel(mch->value()), n = pad.out->value();
      std::vector<const Event *> mine;
      for (int i = 0; i < take.size(); ++i)
        if (pad.in->value() == take[i].n &&
            pad.input(channel->value()) == eventChannel(take[i])) {
          matched[i] = true;
          mine.push_back(&take[i]);
        }
      if (mine.empty())
        continue;
      if (!timed(pad.filters)) {
        bool sounding = false, blocked = false;
        for (const auto *e : mine) {
          int v = e->v ? filtered(pad.filters, e->v) : 0;
          if (e->v)
            blocked = !v;
          if (!v && (e->v || (blocked && !sounding)))
            continue;
          sounding = v > 0;
          message(e->ms, v ? 0x90 : 0x80, c, n, v ? v : e->releaseVelocity);
        }
        continue;
      }
      // Simulate the frames, a little past the take for delays and tails.
      pf::Chain run;
      const auto stages = views(pad.filters);
      int now = mine.front()->ms, out = 0, release = 0;
      size_t next = 0;
      run.input(0); // start from silence, as the live chain does
      run.step(stages, 0);
      while (true) {
        const bool event = next < mine.size() && mine[next]->ms <= now;
        if (event) {
          release = mine[next]->releaseVelocity;
          run.input(mine[next++]->v / 127.);
        }
        auto o = run.step(stages, 0);
        int v = o ? midiValue(*o) : 0;
        if (v != out) {
          if (v)
            message(now, out ? 0xa0 : 0x90, c, n, v);
          else
            message(now, 0x80, c, n, release);
          out = v;
        }
        if (next >= mine.size() && now >= duration + 10000)
          break;
        if (next < mine.size() && mine[next]->ms <= now)
          continue;
        int then = now + 10;
        if (next < mine.size())
          then = std::min(then, mine[next]->ms);
        o = run.step(stages, (then - now) / 1000.);
        now = then;
        v = o ? midiValue(*o) : 0;
        if (v != out) {
          if (v)
            message(now, out ? 0xa0 : 0x90, c, n, v);
          else
            message(now, 0x80, c, n, release);
          out = v;
        }
      }
      if (out)
        message(now, 0x80, c, n, release);
    }
    for (int i = 0; i < take.size(); ++i)
      if (!matched[i])
        message(take[i].ms, take[i].v ? 0x90 : 0x80, mch->value(), take[i].n,
                take[i].v ? take[i].v : take[i].releaseVelocity);
    std::stable_sort(notes.begin(), notes.end(), [](const auto &a,
                                                    const auto &b) {
      return a.first < b.first;
    });
    QByteArray track = QByteArray::fromHex("00ff510307a120");
    int time = 0;
    auto delta = [&](int t) {
      int d = t - time;
      time = t;
      if (d >= 16384)
        track.append(char(128 | (d >> 14)));
      if (d >= 128)
        track.append(char(128 | ((d >> 7) & 127)));
      track.append(char(d & 127));
    };
    for (const auto &[ms, bytes] : notes) {
      delta(ms);
      track += bytes;
    }
    delta(std::max(duration, time));
    track += QByteArray::fromHex("ff2f00");
    QByteArray bytes =
        QByteArray::fromHex("4d546864000000060000000101f44d54726b");
    QDataStream out(&bytes, QIODevice::Append);
    out << quint32(track.size());
    bytes += track;
    return bytes;
  }
  void labelFile(const QString &path) {
    fileName->setText(fileName->fontMetrics().elidedText(
        QFileInfo(path).fileName(), Qt::ElideMiddle, 260));
    fileName->setToolTip(path);
  }
  bool writeTake(const QString &path, bool midi) {
    QSaveFile f(path);
    auto bytes = midi ? midiFile() : jsonTake();
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() ||
        !f.commit()) {
      if (!testMode)
        QMessageBox::warning(this, "Enregistrement impossible",
                             path + "\n" + f.errorString());
      return false;
    }
    if (!midi) {
      unsaved = false;
      labelFile(path);
    } else
      info->setText("MIDI exporté");
    return true;
  }
  bool readTake(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 64000000)
      return false;
    auto o = QJsonDocument::fromJson(f.readAll()).object();
    int length = o.value("durationMs").toInt(-1);
    auto rows = o.value("events").toArray();
    if (o.value("format").toString() != "DrumBridge.take" || length < 1 ||
        length > limit || rows.empty())
      return false;
    QVector<Event> candidate;
    for (auto row : rows) {
      auto a = row.toArray();
      Event e{a.at(0).toInt(-1), a.at(1).toInt(-1), a.at(2).toInt(-1)};
      if (a.size() < 3 || a.size() > 5)
        return false;
      if (a.size() > 3) {
        e.releaseVelocity = a[3].toInt(-1);
        if ((e.v != 0 && e.releaseVelocity != 0) || e.releaseVelocity < 0 ||
            e.releaseVelocity > 127)
          return false;
      }
      if (a.size() > 4) {
        e.channel = a[4].toInt(-1);
        if (e.channel < 0 || e.channel > 16)
          return false;
      }
      if (e.ms < 0 || e.ms >= length ||
          (!candidate.empty() && e.ms < candidate.last().ms) || e.n < 0 ||
          e.n > 127 || e.v < 0 || e.v > 127)
        return false;
      candidate.append(e);
    }
    take.swap(candidate);
    duration = length;
    unsaved = false;
    labelFile(path);
    controls();
    return true;
  }
  void chooseSave(bool midi) {
    QString ext = midi ? "mid" : "json";
    QFileDialog dialog(
        this, midi ? "Exporter les notes MIDI" : "Sauver la prise", folder,
        midi ? "MIDI (*.mid)" : "Prise Midi<->Osc (*.json)");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(ext);
    dialog.selectFile(QFileInfo(suggested(ext)).fileName());
    if (dialog.exec() == QDialog::Accepted)
      writeTake(dialog.selectedFiles().first(), midi);
  }
  bool replaceTake() {
    return !unsaved ||
           QMessageBox::question(this, "Prise non sauvegardée",
                                 "Abandonner la prise non sauvegardée ?",
                                 QMessageBox::Yes | QMessageBox::No,
                                 QMessageBox::No) == QMessageBox::Yes;
  }
  void closeEvent(QCloseEvent *event) override {
    if (transport != Idle)
      finish();
    if (!replaceTake())
      event->ignore();
    else
      event->accept();
  }
  void route(int ch, int n, int v, int releaseVelocity = 0) {
    for (auto &p : pads)
      if (p.in->value() == n && p.input(channel->value()) == ch)
        hit(p, v, releaseVelocity);
  }
  void displayTime() {
    bool recording = transport == Recording;
    int total = recording || take.empty() ? limit : duration;
    int now = transport == Idle
                  ? (take.empty() ? 0 : duration)
                  : int(qMin<qint64>(clock.elapsed() - cycleStart, total));
    progress->setRange(0, total);
    progress->setValue(now);
    progress->setFormat(QString("%1 / %2 s    ·    %3 év.")
                            .arg(now / 1000., 0, 'f', 1)
                            .arg(total / 1000., 0, 'f', 1)
                            .arg(recording ? pending.size() : take.size()));
  }
  void controls() {
    saveTake->setEnabled(transport == Idle && !take.empty());
    exportMidi->setEnabled(transport == Idle && !take.empty());
    openTake->setEnabled(transport == Idle);
    rec->setEnabled(transport == Idle);
    play->setEnabled(transport == Idle && !take.empty());
    stop->setEnabled(transport != Idle);
    rec->setChecked(transport == Recording);
    play->setChecked(transport == Playing);
    rec->setText(transport == Recording ? "● REC…" : "● REC");
    displayTime();
  }
  void finish() {
    tick.stop();
    if (transport == Recording) {
      if (!pending.empty()) {
        duration =
            std::clamp(int(clock.elapsed()), pending.last().ms + 1, limit);
        take.swap(pending);
        pending.clear();
        info->setText("Prise prête");
        {
          unsaved = true;
          fileName->setText("Prise non sauvegardée");
          fileName->setToolTip({});
          QDir().mkpath(folder);
          QString path = suggested("json");
          if (QFile::exists(path))
            path = QDir(folder).filePath(
                QUuid::createUuid().toString(QUuid::WithoutBraces) + ".json");
          writeTake(path, false);
        }
      } else
        info->setText("Aucun événement reçu");
    }
    transport = Idle;
    controls();
  }
  void record() {
    if (input.state() != QAbstractSocket::BoundState) {
      info->setText("Port OSC indisponible");
      controls();
      return;
    }
    pending.clear();
    learning = -1;
    if (!replaceTake()) {
      controls();
      return;
    }
    cycleStart = 0;
    transport = Recording;
    clock.start();
    tick.start();
    controls();
  }
  void advance() {
    qint64 now = clock.elapsed() - cycleStart;
    if (transport == Recording && now >= limit) {
      finish();
      return;
    }
    if (transport == Playing) {
      auto playUntil = [this](qint64 position) {
        while (cursor < take.size() && take[cursor].ms <= position) {
          const auto &e = take[cursor++];
          route(eventChannel(e), e.n, e.v, e.releaseVelocity);
        }
      };
      playUntil(now);
      if (now >= duration) {
        if (!loopPlayback->isChecked()) {
          finish();
          return;
        }
        // Preserve the original clock phase, skipping missed cycles after
        // sleep.
        cycleStart += now - now % duration;
        cursor = 0;
        reset();
        playUntil(now % duration);
      }
    }
    displayTime();
  }
  void replay() {
    if (take.empty())
      return;
    reset();
    cursor = 0;
    cycleStart = 0;
    transport = Playing;
    clock.start();
    tick.start();
    controls();
    advance();
  }
  void receive() {
    for (int count = 0; count < 128 && input.hasPendingDatagrams(); ++count) {
      auto data = input.receiveDatagram().data();
      std::vector<osc::Message> messages;
      if (!osc::decode(reinterpret_cast<const uint8_t *>(data.constData()),
                       data.size(), messages))
        continue;
      for (auto &m : messages) {
        const bool off = m.address == "/OSCNOTEOF";
        if (off ? (m.args.size() != 2 && m.args.size() != 3)
                : (m.address != address->text().toStdString() ||
                   m.args.size() != 3))
          continue;
        auto arg = [&](int i) -> int {
          if (auto a = std::get_if<int32_t>(&m.args[i]))
            return *a;
          if (auto a = std::get_if<float>(&m.args[i]);
              a && *a >= 0 && *a <= 127 && std::floor(*a) == *a)
            return int(*a);
          return -1;
        };
        int n = arg(1), velocity = m.args.size() == 3 ? arg(2) : 0;
        if (velocity < 0 || velocity > 127)
          continue;
        int v = off ? 0 : velocity, rv = off ? velocity : 0;
        const int ch = arg(0);
        if (ch < 0 || ch > 16 || n < 0 || n > 127)
          continue;
        const bool learn = learning >= 0 && v;
        if (learn) {
          pads[learning].in->setValue(n);
          pads[learning].inChannel->setCurrentIndex(
              ch == channel->value() ? 0 : ch + 1);
        }
        // Listen to the general channel and to those the rows ask for.
        if (ch != channel->value() &&
            std::none_of(pads.cbegin(), pads.cend(), [&](const Pad &p) {
              return p.input(channel->value()) == ch;
            }))
          continue;
        if (transport == Recording) {
          int t = int(clock.elapsed());
          if (t < limit)
            pending.append(Event{t, n, v, rv, ch});
          else
            finish();
        }
        if (learn) {
          learning = -1;
          showFilters();
          info->setText(
              QString("Note apprise • %1 • canal %2").arg(n).arg(ch));
          continue;
        }
        route(ch, n, v, rv);
      }
    }
    if (input.hasPendingDatagrams())
      QTimer::singleShot(0, this, [this] { receive(); });
  }
  void add(QJsonArray r) {
    int i = pads.size();
    table->insertRow(i);
    Pad p{number(r[0].toInt()), number(r[2].toInt()),
          new QLineEdit(r[1].toString()), new QProgressBar};
    p.midiChannel->addItem("Global");
    for (int c = 1; c <= 16; ++c)
      p.midiChannel->addItem(QString::number(c));
    p.midiChannel->setCurrentIndex(std::clamp(r.at(3).toInt(), 0, 16));
    p.filters = pxs::interaction::interactionFiltersFromJson(
        QJsonObject{{"filters", r.at(4).toArray()}});
    p.filterButton = new QPushButton;
    p.inChannel = new QComboBox;
    p.inChannel->addItem("Global");
    for (int c = 0; c <= 16; ++c)
      p.inChannel->addItem(QString::number(c));
    p.inChannel->setCurrentIndex(std::clamp(r.at(5).toInt(-1), -1, 16) + 1);
    p.inChannel->setToolTip(
        "Canal d’entrée · Global suit le canal de l’entrée OSC");
    connect(p.inChannel, &QComboBox::currentIndexChanged, this,
            [this] { reset(); });
    p.midiChannel->setToolTip(
        "Canal MIDI de sortie · Global suit le canal général");
    connect(p.midiChannel, &QComboBox::currentIndexChanged, this,
            [this] { reset(); });
    pxs::setRole(p.path, "field");
    p.in->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    p.out->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    p.meter->setFixedHeight(22);
    pxs::setRole(p.meter, "signalMeter");
    p.meter->setRange(0, 127);
    p.meter->setValue(0);
    p.meter->setFormat("%v");
    auto test = new QPushButton("Test");
    auto centered = [](QWidget *field) {
      auto cell = new QWidget;
      auto layout = new QHBoxLayout(cell);
      layout->setContentsMargins(3, 3, 3, 3);
      layout->addWidget(field);
      return cell;
    };
    QWidget *cells[] = {test,  p.inChannel,   p.in,    p.path,
                        p.out, p.midiChannel, p.meter, p.filterButton};
    for (int column = 0; column < 8; ++column)
      table->setCellWidget(i, column, centered(cells[column]));
    pads.append(p);
    labelFilters(pads.last());
    connect(p.filterButton, &QPushButton::clicked, this,
            [this, button = p.filterButton] {
              for (int j = 0; j < pads.size(); ++j)
                if (pads[j].filterButton == button)
                  table->selectRow(j);
            });
    connect(p.path, &QLineEdit::editingFinished, this,
            [this] { showFilters(); });
    // Test plays the whole row: a hit, then its release 100 ms later.
    auto gate = new QTimer(test);
    gate->setSingleShot(true);
    gate->setTimerType(Qt::PreciseTimer);
    gate->setInterval(100);
    auto play = [this, test](int velocity) {
      for (int j = 0; j < pads.size(); ++j)
        if (table->cellWidget(j, 0)->isAncestorOf(test)) {
          table->selectRow(j); // the filter panel shows it going through
          hit(pads[j], velocity);
        }
    };
    connect(gate, &QTimer::timeout, this, [play] { play(0); });
    connect(test, &QPushButton::clicked, this, [play, gate] {
      if (gate->isActive())
        play(0); // still sounding: end it before hitting again
      play(100);
      gate->start();
    });
    connect(p.in, &QSpinBox::valueChanged, this, [this] { reset(); });
    for (auto *spin : {p.in, p.out})
      connect(spin, &QSpinBox::valueChanged, this, [this] { touch(); });
    for (auto *box : {p.midiChannel, p.inChannel})
      connect(box, &QComboBox::currentIndexChanged, this, [this] { touch(); });
    connect(p.path, &QLineEdit::textChanged, this, [this] { touch(); });
    pads.last().wasTimed = timed(pads.last().filters);
  }
  void labelFilters(Pad &p) {
    int n = int(p.filters.size());
    p.filterButton->setText(n ? QString("Filtres · %1").arg(n) : "Filtres");
  }
  void showFilters() {
    int i = table->currentRow();
    if (i < 0 || i >= pads.size()) {
      editor->clearSignal();
      return;
    }
    pxs::filterview::Signal signal;
    signal.title = QString("Note %1 · %2")
                       .arg(pads[i].in->value())
                       .arg(pads[i].path->text());
    signal.tooltip = "Vélocité de la note. Avec un filtre temporel, le "
                     "relâchement traverse aussi la chaîne.";
    signal.text = [](double v) { return QString::number(std::lround(v * 127)); };
        auto invert = pxs::core::interaction::Stage::made(pf::Kind::Math);
    invert.name = "Inverser";
    invert.op = pf::MathOp::OneMinus;
    signal.invert = {invert};
    editor->setSignal(signal, pads[i].filters);
  }
  QJsonArray rowsJson() const {
    QJsonArray rows;
    for (const auto &p : pads)
      rows.append(QJsonArray{
          p.in->value(), p.path->text(), p.out->value(),
          p.midiChannel->currentIndex(),
          pxs::interaction::interactionFiltersToJson(p.filters),
          p.inChannel->currentIndex() - 1});
    return rows;
  }
  void declare() {
    docRows = &doc.text("/mapping/rows", "[]");
    docChannel = &doc.number("/mapping/input_channel", 9, 0, 16);
    docMch = &doc.number("/mapping/output_channel", 10, 1, 16);
    docRepeats = &doc.toggle("/mapping/repeats", false);
    docAddress = &doc.text("/network/address", "/OSCNOTEON");
    docPort = &doc.number("/network/port", 3002, 1, 65535);
    docHost = &doc.text("/network/host", "127.0.0.1");
    docDest = &doc.number("/network/dest", 1234, 1, 65535);
    docMode = &doc.number("/network/mode", 0, 0, 1);
    docDevice = &doc.text("/network/device", ""); // "": the virtual port
    docPreset = &doc.text("/session/preset", "");
  }
  // Window to document. False: the document refused the mapping.
  bool gather() {
    const auto rows =
        QJsonDocument(rowsJson()).toJson(QJsonDocument::Compact).toStdString();
    // set() is false for an unchanged value too: compare what is kept.
    docRows->set(rows);
    docChannel->set(channel->value());
    docMch->set(mch->value());
    docRepeats->set(repeats->isChecked());
    docAddress->set(address->text().toStdString());
    docPort->set(port->value());
    docHost->set(host->text().toStdString());
    docDest->set(dest->value());
    docMode->set(mode->currentIndex());
    if (mode->currentIndex())
      docDevice->set(device->currentData().toBool()
                         ? std::string()
                         : device->currentText().toStdString());
    docPreset->set(preset.toStdString());
    if (docRows->value() == rows)
      return true;
    info->setText("Mapping trop grand pour le projet");
    return false;
  }
  QJsonArray documentRows() const {
    return QJsonDocument::fromJson(QByteArray::fromStdString(docRows->value()))
        .array();
  }
  // Document to window.
  void apply() {
    releaseAll();
    channel->setValue(int(docChannel->value()));
    mch->setValue(int(docMch->value()));
    repeats->setChecked(docRepeats->value());
    address->setText(QString::fromStdString(docAddress->value()));
    host->setText(QString::fromStdString(docHost->value()));
    dest->setValue(int(docDest->value()));
    if (port->value() != int(docPort->value())) {
      port->setValue(int(docPort->value()));
      bind();
    }
    load(documentRows());
    mode->setCurrentIndex(int(docMode->value()));
    if (mode->currentIndex()) {
      auto name = QString::fromStdString(docDevice->value());
      if (name.isEmpty() && midi::virtualPorts())
        device->setCurrentIndex(0);
      else if (device->findText(name) >= 0)
        device->setCurrentText(name);
    }
    preset = QString::fromStdString(docPreset->value());
    listPresets();
  }
  // Something was edited. Typing and drags settle into one history step.
  void touch() {
    if (!restoring)
      settle.start();
  }
  void commit() {
    if (restoring)
      return;
    settle.stop();
    auto now = projectJson();
    if (now == recorded)
      return;
    history.push(new Change(recorded, now,
                            [this](const QByteArray &state) { restore(state); }));
    recorded = now;
  }
  void restore(const QByteArray &state) {
    const int row = table->currentRow();
    restoring = true;
    if (doc.load(state.toStdString()))
      apply();
    if (!pads.empty() && row >= 0)
      table->selectRow(std::min(row, int(pads.size()) - 1));
    showFilters();
    restoring = false;
    recorded = projectJson();
    autosave();
  }
  void undo() {
    commit();
    history.undo();
  }
  void redo() {
    commit();
    history.redo();
  }
  // A new document: nothing to go back to.
  void forgetHistory() {
    settle.stop();
    history.clear();
    recorded = projectJson();
  }
  // Undo and redo are the window's, not the text field's that has the focus.
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (event->type() == QEvent::ShortcutOverride) {
      auto *widget = qobject_cast<QWidget *>(watched);
      auto *key = static_cast<QKeyEvent *>(event);
      if (widget && widget->window() == this &&
          (key->matches(QKeySequence::Undo) ||
           key->matches(QKeySequence::Redo))) {
        event->ignore();
        return true;
      }
    }
    return false;
  }
  QByteArray projectJson() {
    gather();
    return QByteArray::fromStdString(doc.toJson());
  }
  void autosave() {
    if (testMode)
      return;
    settings.setValue("project", projectJson());
    settings.setValue("projectFile", projectFile);
    settings.setValue("projectSaved", savedProject);
  }
  void showProjectName() {
    auto name = QApplication::applicationDisplayName();
    if (!projectFile.isEmpty())
      name += " — " + QFileInfo(projectFile).completeBaseName();
    setWindowTitle(name);
  }
  QString projectFolder() const {
    if (!projectFile.isEmpty())
      return QFileInfo(projectFile).absolutePath();
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  }
  bool saveProject(const QString &path) {
    if (!gather())
      return false;
    auto bytes = projectJson();
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() ||
        !f.commit()) {
      info->setText("Projet non enregistré • " + f.errorString());
      return false;
    }
    projectFile = path;
    savedProject = bytes;
    showProjectName();
    autosave();
    info->setText("Projet enregistré • " + QFileInfo(path).fileName());
    return true;
  }
  void chooseSaveProject(bool ask) {
    if (!ask && !projectFile.isEmpty()) {
      saveProject(projectFile);
      return;
    }
    QFileDialog dialog(this, "Enregistrer le projet", projectFolder(),
                       "Projet Midi<->Osc (*.midiosc)");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix("midiosc");
    if (!projectFile.isEmpty())
      dialog.selectFile(projectFile);
    if (dialog.exec() == QDialog::Accepted)
      saveProject(dialog.selectedFiles().first());
  }
  bool openProject(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 16000000) {
      info->setText("Projet illisible");
      return false;
    }
    const auto bytes = f.readAll();
    const auto before = projectJson().toStdString();
    if (!doc.load(bytes.toStdString()) ||
        !validRows(QJsonDocument::fromJson(
                       QByteArray::fromStdString(docRows->value()))
                       .array())) {
      doc.load(before);
      info->setText("Projet invalide");
      return false;
    }
    restoring = true;
    apply();
    restoring = false;
    forgetHistory();
    projectFile = path;
    savedProject = projectJson();
    showProjectName();
    autosave();
    info->setText("Projet ouvert • " + QFileInfo(path).fileName());
    return true;
  }
  void chooseOpenProject() {
    auto path = QFileDialog::getOpenFileName(this, "Ouvrir un projet",
                                             projectFolder(),
                                             "Projet Midi<->Osc (*.midiosc)");
    if (path.isEmpty())
      return;
    if (projectJson() != savedProject &&
        QMessageBox::question(
            this, "Projet non enregistré",
            "Abandonner les modifications non enregistrées ?",
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No) != QMessageBox::Yes)
      return;
    openProject(path);
  }
  // A preset holds /mapping: rows, filters and channels, not the network.
  std::map<std::string, std::string> snapshot() {
    gather();
    return tree::capture(doc.tree(),
                         tree::presetParameters(doc.tree(), "/mapping"))
        .values;
  }
  int presetIndex(const QString &name) {
    const auto &all = doc.library().presets();
    for (size_t i = 0; i < all.size(); ++i)
      if (all[i].name == name.toStdString())
        return int(i);
    return -1;
  }
  void listPresets() {
    QSignalBlocker guard(presetList);
    presetList->clear();
    presetList->addItem("— Aucun —");
    for (const auto &name : doc.presets())
      presetList->addItem(QString::fromStdString(name));
    presetList->setCurrentIndex(std::max(0, presetList->findText(preset)));
  }
  void savePreset(const QString &name) {
    preset = name;
    if (!gather())
      return;
    int i = presetIndex(name);
    if (i < 0)
      doc.library().capture(doc.tree(), "/mapping", name.toStdString());
    else
      doc.library().updateFromLive(doc.tree(), i);
    listPresets();
    commit();
    autosave();
    info->setText("Preset enregistré • " + name);
  }
  void savePresetAs() {
    bool ok = false;
    auto name = QInputDialog::getText(this, "Enregistrer le preset", "Nom",
                                      QLineEdit::Normal, preset, &ok)
                    .trimmed();
    if (!ok || name.isEmpty())
      return;
    if (name != preset && presetIndex(name) >= 0 &&
        QMessageBox::question(this, "Preset existant",
                              "Remplacer « " + name + " » ?") !=
            QMessageBox::Yes)
      return;
    savePreset(name);
  }
  bool recallPreset(const QString &name) {
    gather();
    const auto before = docRows->value();
    if (!doc.recall(name.toStdString()) || !validRows(documentRows())) {
      docRows->set(before);
      info->setText("Preset invalide");
      return false;
    }
    docPreset->set(name.toStdString());
    apply();
    commit();
    autosave();
    return true;
  }
  void choosePreset(const QString &name) {
    if (presetIndex(name) < 0) {
      preset.clear();
      commit();
      return;
    }
    int current = presetIndex(preset);
    if ((current < 0 ||
         snapshot() != doc.library().presets()[current].values) &&
        QMessageBox::question(
            this, "Réglages non enregistrés",
            "Abandonner les réglages actuels et charger « " + name + " » ?",
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No) != QMessageBox::Yes) {
      listPresets();
      return;
    }
    recallPreset(name);
  }
  void removePreset() {
    if (preset.isEmpty() ||
        QMessageBox::question(this, "Supprimer le preset",
                              "Supprimer « " + preset + " » ?") !=
            QMessageBox::Yes)
      return;
    doc.forget(preset.toStdString());
    preset.clear();
    listPresets();
    commit();
    autosave();
  }
  void reset() {
    for (auto &p : pads)
      p.last = -1;
  }
  void load(QJsonArray rows) {
    learning = -1;
    table->setRowCount(0);
    pads.clear();
    for (auto r : rows)
      add(r.toArray());
    showFilters();
  }
public:
  Bridge(bool testing) : testMode(testing) {
    declare();
    showProjectName();
    resize(1280, 884);
    for (auto line : {address, host}) {
      pxs::setRole(line, "field");
      line->setFixedHeight(28);
    }
    progress->setFixedHeight(22);
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(10);
    auto row = [&] {
      auto l = new QHBoxLayout;
      l->setSpacing(10);
      layout->addLayout(l);
      return l;
    };
    auto button = [&](QHBoxLayout *l, QString text, auto fn) {
      auto b = new QPushButton(text);
      l->addWidget(b);
      connect(b, &QPushButton::clicked, this, fn);
    };
    auto top = row();
    auto title = new QLabel(QApplication::applicationDisplayName());
    pxs::setRole(title, "title");
    auto mark = new QLabel;
    mark->setPixmap(QApplication::windowIcon().pixmap(QSize(34, 34)));
    top->addWidget(mark);
    top->addWidget(title);
    top->addWidget(state);
    top->addStretch();
    auto *back = new QPushButton("↶ Annuler"),
         *forth = new QPushButton("↷ Rétablir");
    for (auto *b : {back, forth}) {
      b->setEnabled(false);
      top->addWidget(b);
    }
    connect(back, &QPushButton::clicked, this, [this] { undo(); });
    connect(forth, &QPushButton::clicked, this, [this] { redo(); });
    connect(&history, &QUndoStack::canUndoChanged, back,
            &QPushButton::setEnabled);
    connect(&history, &QUndoStack::canRedoChanged, forth,
            &QPushButton::setEnabled);
    button(top, "Ouvrir un projet…", [this] { chooseOpenProject(); });
    button(top, "Enregistrer le projet", [this] { chooseSaveProject(false); });
    button(top, "Enregistrer le projet sous…",
           [this] { chooseSaveProject(true); });
    auto shortcut = [this](QKeySequence::StandardKey key, auto fn) {
      connect(new QShortcut(key, this), &QShortcut::activated, this, fn);
    };
    shortcut(QKeySequence::Undo, [this] { undo(); });
    shortcut(QKeySequence::Redo, [this] { redo(); });
    qApp->installEventFilter(this);
    history.setUndoLimit(200);
    settle.setSingleShot(true);
    settle.setInterval(400);
    connect(&settle, &QTimer::timeout, this, [this] { commit(); });
    voices.setTimerType(Qt::PreciseTimer);
    voices.setInterval(10);
    connect(&voices, &QTimer::timeout, this, [this] { pulse(); });
    shortcut(QKeySequence::Open, [this] { chooseOpenProject(); });
    shortcut(QKeySequence::Save, [this] { chooseSaveProject(false); });
    shortcut(QKeySequence::SaveAs, [this] { chooseSaveProject(true); });
    auto presetRow = row();
    presetRow->addWidget(new QLabel("Preset"));
    presetList->setMinimumWidth(240);
    presetList->setToolTip("Mapping, filtres et canaux MIDI");
    presetRow->addWidget(presetList);
    button(presetRow, "Enregistrer", [this] {
      if (preset.isEmpty())
        savePresetAs();
      else
        savePreset(preset);
    });
    button(presetRow, "Enregistrer sous…", [this] { savePresetAs(); });
    button(presetRow, "Supprimer", [this] { removePreset(); });
    presetRow->addStretch();
    connect(presetList, &QComboBox::activated, this, [this](int i) {
      choosePreset(i > 0 ? presetList->itemText(i) : QString());
    });
    auto in = row();
    in->addWidget(new QLabel("Entrée OSC"));
    in->addWidget(address, 1);
    in->addWidget(new QLabel("/OSCNOTEOF"));
    in->addWidget(new QLabel("Port"));
    in->addWidget(port);
    in->addWidget(new QLabel("Canal"));
    in->addWidget(channel);
    auto out = row();
    out->addWidget(new QLabel("Sortie"));
    mode->addItems({"OSC", "MIDI"});
    out->addWidget(mode);
    out->addWidget(host, 1);
    out->addWidget(dest);
    out->addWidget(device, 1);
    mch->setPrefix("Canal ");
    out->addWidget(mch);
    auto scan = new QPushButton("Actualiser");
    out->addWidget(scan);
    auto change = [this, scan](int m) {
      host->setVisible(!m);
      dest->setVisible(!m);
      device->setVisible(m);
      mch->setVisible(m);
      scan->setVisible(m);
      reset();
      if (m)
        refresh();
      connectMidi();
      if (!m)
        info->clear();
    };
    connect(mode, &QComboBox::currentIndexChanged, this, change);
    connect(device, &QComboBox::currentIndexChanged, this,
            [this] { connectMidi(); });
    connect(scan, &QPushButton::clicked, this, [this] {
      refresh();
      connectMidi();
    });
    connect(repeats, &QCheckBox::toggled, this, [this] { reset(); });
    connect(port, &QSpinBox::editingFinished, this, [this] { bind(); });
    connect(&input, &QUdpSocket::readyRead, this, [this] { receive(); });
    auto deck = row();
    deck->addWidget(rec);
    deck->addWidget(play);
    deck->addWidget(stop);
    loopPlayback->setToolTip(
        "Répéter toute la prise. Décocher pour finir le tour en cours.");
    deck->addWidget(loopPlayback);
    deck->addWidget(progress, 1);
    auto files = row();
    files->addWidget(openTake);
    files->addWidget(saveTake);
    files->addWidget(exportMidi);
    fileName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    files->addWidget(fileName, 1);
    connect(saveTake, &QPushButton::clicked, this,
            [this] { chooseSave(false); });
    connect(exportMidi, &QPushButton::clicked, this,
            [this] { chooseSave(true); });
    connect(openTake, &QPushButton::clicked, this, [this] {
      auto path = QFileDialog::getOpenFileName(this, "Ouvrir une prise", folder,
                                               "Prise Midi<->Osc (*.json)");
      if (!path.isEmpty() && replaceTake() && !readTake(path))
        QMessageBox::warning(
            this, "Lecture impossible",
            "Fichier inaccessible ou prise Midi<->Osc invalide.");
    });
    tick.setTimerType(Qt::PreciseTimer);
    tick.setInterval(2);
    connect(&tick, &QTimer::timeout, this, [this] { advance(); });
    connect(rec, &QPushButton::clicked, this, [this] { record(); });
    connect(stop, &QPushButton::clicked, this, [this] { finish(); });
    connect(play, &QPushButton::clicked, this, [this] { replay(); });
    controls();
    pxs::setRole(table, "table");
    table->setAlternatingRowColors(false);
    rec->setCheckable(true);
    play->setCheckable(true);
    pxs::setButtonColor(rec, pxs::current().bad);
    pxs::setButtonColor(play, pxs::current().ok);
    pxs::setRole(progress, "signalMeter");
    table->setHorizontalHeaderLabels(
        {"", "Canal IN", "Note IN", "Adresse OSC", "Note OUT", "Canal OUT",
         "Vélocité", "Filtres"});
    table->verticalHeader()->hide();
    table->verticalHeader()->setDefaultSectionSize(34);
    table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    table->setColumnWidth(0, 70);
    table->setColumnWidth(1, 96);
    table->setColumnWidth(2, 80);
    table->setColumnWidth(4, 80);
    table->setColumnWidth(5, 96);
    table->setColumnWidth(6, 124);
    table->setColumnWidth(7, 100);
    table->setShowGrid(false);
    auto split = new QSplitter;
    split->addWidget(table);
    split->addWidget(editor);
    split->setChildrenCollapsible(false);
    split->setStretchFactor(0, 1);
    editor->setMinimumWidth(300);
    split->setSizes({900, 340});
    layout->addWidget(split, 1);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    connect(table, &QTableWidget::currentCellChanged, this,
            [this](int row, int, int previous) {
              if (row != previous)
                showFilters();
            });
    connect(editor, &pxs::filterview::FilterEditor::chainChanged, this,
            [this](const FilterChain &chain, bool final) {
              int i = table->currentRow();
              if (i < 0 || i >= pads.size())
                return;
              auto &p = pads[i];
              // Another way of following the note: let go of it first.
              if (timed(chain) != p.wasTimed || chain.empty()) {
                if (p.sounding)
                  send(p, 0);
                stopVoice(p);
              }
              p.filters = chain;
              p.wasTimed = timed(chain);
              p.last = -1;
              labelFilters(p);
              if (final)
                touch();
            });
    auto bar = row();
    button(bar, "+ Ligne", [this] {
      add({60, "/note", 60});
      table->scrollToBottom();
      commit();
    });
    button(bar, "− Ligne", [this] {
      int i = table->currentRow();
      if (i >= 0) {
        learning = -1;
        releaseAll();
        pads.removeAt(i);
        table->removeRow(i);
        showFilters();
        commit();
      }
    });
    button(bar, "Learn", [this] {
      learning = learning < 0 ? table->currentRow() : -1;
      info->setText(learning < 0 ? "Sélectionne une ligne"
                                 : "En attente d’une frappe…");
    });
    bar->addStretch();
    bar->addWidget(repeats);
    auto bottom = row();
    bottom->addWidget(info, 1);
    button(bottom, "Relâcher les notes", [this] { releaseAll(); });
    if (testing) {
      port->setValue(49302);
      dest->setValue(49124);
    } else {
      port->setValue(settings.value("port", 3002).toInt());
      address->setText(settings.value("address", "/OSCNOTEON").toString());
      channel->setValue(settings.value("channel", 9).toInt());
      host->setText(settings.value("host", "127.0.0.1").toString());
      dest->setValue(settings.value("dest", 1234).toInt());
      mch->setValue(settings.value("mch", 10).toInt());
      repeats->setChecked(settings.value("filter", false).toBool());
    }
    const bool restore = !testing && settings.contains("project");
    load(!testing && !restore && settings.contains("rows")
             ? QJsonDocument::fromJson(settings.value("rows").toByteArray())
                   .array()
             : defaults());
    change(0);
    listPresets();
    if (restore &&
        doc.load(settings.value("project").toByteArray().toStdString()) &&
        validRows(documentRows())) {
      apply();
      projectFile = settings.value("projectFile").toString();
      savedProject = settings.value("projectSaved").toByteArray();
      showProjectName();
    } else
      savedProject = projectJson(); // an untouched session asks nothing
    auto retry = new QTimer(this);
    connect(retry, &QTimer::timeout, this, [this] {
      if (input.state() != QAbstractSocket::BoundState)
        bind();
    });
    if (!testing)
      retry->start(1500);
    bind();
    for (auto *spin : {port, channel, dest, mch})
      connect(spin, &QSpinBox::valueChanged, this, [this] { touch(); });
    for (auto *line : {address, host})
      connect(line, &QLineEdit::textChanged, this, [this] { touch(); });
    for (auto *box : {mode, device})
      connect(box, &QComboBox::currentIndexChanged, this, [this] { touch(); });
    connect(repeats, &QCheckBox::toggled, this, [this] { touch(); });
    restoring = false;
    recorded = projectJson();
  }
  ~Bridge() {
    qApp->removeEventFilter(this);
    autosave(); // while the MIDI port is still known
    release();
  }
  int verify() {
    QUdpSocket sink;
    if (!input.isValid() || !sink.bind(QHostAddress::LocalHost, 49124,
                                       QUdpSocket::DontShareAddress))
      return 1;
    auto send = [&](int n, int c = 9, int off = -1) {
      auto b = off == -2 ? osc::encode({"/OSCNOTEOF", "ii", {c, n}})
                         : osc::encode({off < 0 ? "/OSCNOTEON" : "/OSCNOTEOF",
                                        "iii",
                                        {c, n, off < 0 ? 101 : off}});
      sink.writeDatagram((const char *)b.data(), b.size(),
                         QHostAddress::LocalHost, 49302);
      if (input.waitForReadyRead(100))
        receive();
    };
    for (auto p : pads) {
      send(p.in->value());
      if (!sink.waitForReadyRead(200))
        return 2;
      auto expected = osc::encode({p.path->text().toStdString(), "i", {101}});
      if (sink.receiveDatagram().data() !=
          QByteArray((const char *)expected.data(), expected.size()))
        return 3;
    }
    send(36);
    if (!sink.waitForReadyRead(200))
      return 4;
    sink.receiveDatagram();
    repeats->setChecked(true);
    send(36);
    if (!sink.waitForReadyRead(200))
      return 5;
    sink.receiveDatagram();
    send(36);
    send(38, 1);
    send(1);
    if (sink.waitForReadyRead(100))
      return 6;
    qInfo() << "OSC OK";

    auto wait = [](int ms) {
      QEventLoop loop;
      QTimer::singleShot(ms, Qt::PreciseTimer, &loop, &QEventLoop::quit);
      loop.exec();
    };
    QTemporaryDir tmp(QDir::temp().filePath("Midi-Osc-test-XXXXXX"));
    if (!tmp.isValid())
      return 20;
    folder = tmp.path();
    repeats->setChecked(false);
    rec->click();
    send(36);
    wait(85);
    send(38);
    send(36, 9, 42);
    wait(20);
    stop->click();
    auto original = jsonTake();
    auto path = fileName->toolTip();
    take.clear();
    duration = 0;
    if (!readTake(path) || jsonTake() != original)
      return 21;
    auto mid = folder + "/test.mid";
    if (!writeTake(mid, true) || readTake(mid) || jsonTake() != original)
      return 22;
    QFile file(mid);
    if (!file.open(QIODevice::ReadOnly))
      return 23;
    auto fileBytes = file.readAll();
    if (!fileBytes.startsWith("MThd") ||
        !fileBytes.contains(QByteArray::fromHex("992465")) ||
        !fileBytes.contains(QByteArray::fromHex("89242a")) ||
        !fileBytes.endsWith(QByteArray::fromHex("ff2f00")))
      return 24;
    qInfo() << "Save + reload + MIDI file OK";
    if (take.size() != 3 || take[1].ms - take[0].ms < 70)
      return 11;
    while (sink.hasPendingDatagrams())
      sink.receiveDatagram();
    play->click();
    wait(35);
    auto check = [&](std::string path, int value = 101) {
      if (!sink.hasPendingDatagrams())
        return false;
      auto b = osc::encode({path, "i", {value}});
      return sink.receiveDatagram().data() ==
             QByteArray((const char *)b.data(), b.size());
    };
    if (!check("/kick") || sink.hasPendingDatagrams())
      return 12;
    wait(120);
    if (!check("/snare") || !check("/kick", 0) || transport != Idle)
      return 13;
    play->click();
    wait(25);
    stop->click();
    wait(100);
    if (!check("/kick") || sink.hasPendingDatagrams())
      return 14;
    loopPlayback->setChecked(true);
    play->click();
    wait(duration + 35);
    if (transport != Playing || !check("/kick") || !check("/snare") ||
        !check("/kick", 0) || !check("/kick"))
      return 34;
    loopPlayback->setChecked(false);
    wait(duration);
    if (transport != Idle || !check("/snare") || !check("/kick", 0) ||
        sink.hasPendingDatagrams())
      return 35;
    loopPlayback->setChecked(true);
    play->click();
    wait(25);
    stop->click();
    wait(duration + 20);
    if (transport != Idle || !check("/kick") || sink.hasPendingDatagrams())
      return 36;
    loopPlayback->setChecked(false);
    qInfo() << "Loop + finish cycle + stop OK";
    repeats->setChecked(true);
    send(36, 9, -2);
    wait(5);
    if (!check("/kick", 0))
      return 25;
    rec->click();
    send(36);
    wait(140);
    if (!check("/kick") || sink.hasPendingDatagrams() ||
        pads[0].meter->value() != 101)
      return 26;
    send(36, 9, 42);
    wait(10);
    if (!check("/kick", 0) || pads[0].meter->value() != 0)
      return 27;
    stop->click();
    qInfo() << "REC + replay + stop OK";
    pads[0].midiChannel->setCurrentIndex(16);
    pads[1].midiChannel->setCurrentIndex(1);
    load(rowsJson());
    if (pads[1].channel(10) != 1 || pads[2].channel(10) != 10 ||
        !midiFile().contains(QByteArray::fromHex("9f2465")) ||
        !midiFile().contains(QByteArray::fromHex("8f242a")))
      return 31;
    // Filters: per row, applied to the hit only, saved with rows and presets.
    loopPlayback->setChecked(false);
    repeats->setChecked(false);
    releaseAll();
    wait(20);
    while (sink.hasPendingDatagrams())
      sink.receiveDatagram();
    auto received = [&](std::string address, int value) {
      if (!sink.hasPendingDatagrams() && !sink.waitForReadyRead(200))
        return false;
      auto b = osc::encode({address, "i", {value}});
      return sink.receiveDatagram().data() ==
             QByteArray((const char *)b.data(), b.size());
    };
    const auto unfiltered = snapshot();
    pads[0].filters = {pxs::core::interaction::Stage::remap(0, 1, 0, 0.5)};
    send(36);
    if (!received("/kick", 51))
      return 40;
    send(36, 9, 42);
    if (!received("/kick", 0))
      return 41;
    // A hit filtered to 0 sends nothing, and neither does its release.
    pads[0].filters = {pxs::core::interaction::Stage::remap(0, 1, 0, 0)};
    send(36);
    send(36, 9, 42);
    if (sink.waitForReadyRead(100))
      return 42;
    if (midiFile().contains(QByteArray::fromHex("9f24")) ||
        midiFile().contains(QByteArray::fromHex("8f24")))
      return 43;
    pads[0].filters = {pxs::core::interaction::Stage::remap(0, 1, 0, 0.5)};
    if (!midiFile().contains(QByteArray::fromHex("9f2433")))
      return 44;
    savePreset("a");
    const auto saved = snapshot();
    load(defaults());
    channel->setValue(1);
    if (!recallPreset("a") || snapshot() != saved || saved == unfiltered ||
        pads[0].filters.size() != 1 || pads[0].channel(10) != 16 ||
        channel->value() != 9)
      return 45;
    send(36);
    if (!received("/kick", 51))
      return 46;
    send(36, 9, 42);
    if (!received("/kick", 0))
      return 47;
    pads[0].filters.clear();
    pads[0].midiChannel->setCurrentIndex(16);
    repeats->setChecked(true);
    qInfo() << "Filters + presets OK";
    // The project file carries the mapping, the network and the presets.
    const auto project = folder + "/test.midiosc";
    pads[0].filters = {pxs::core::interaction::Stage::remap(0, 1, 0, 0.5)};
    dest->setValue(4321);
    const auto kept = rowsJson();
    if (!saveProject(project))
      return 60;
    pads[0].filters.clear();
    doc.forget("a");
    dest->setValue(49124);
    load(defaults());
    if (!openProject(project) || rowsJson() != kept || dest->value() != 4321 ||
        presetIndex("a") < 0 || preset != "a" || projectJson() != savedProject)
      return 61;
    if (openProject(path) || rowsJson() != kept) // a take is not a project
      return 62;
    pads[0].filters.clear();
    pads[0].midiChannel->setCurrentIndex(16);
    dest->setValue(49124);
    qInfo() << "Project file OK";
    // Undo and redo: rows, filters, settings and presets.
    {
      forgetHistory();
      const auto start = rowsJson();
      pads[0].path->setText("/undone");
      commit();
      add({60, "/note", 60});
      commit();
      channel->setValue(5);
      commit();
      pads[0].filters = {pxs::core::interaction::Stage::remap(0, 1, 0, 0.5)};
      commit();
      savePreset("undo");
      if (history.count() != 5)
        return 70;
      undo();
      if (presetIndex("undo") >= 0)
        return 71;
      undo();
      if (!pads[0].filters.empty() || channel->value() != 5)
        return 72;
      undo();
      undo();
      undo();
      if (rowsJson() != start || channel->value() != 9 || history.canUndo())
        return 73;
      for (int i = 0; i < 5; ++i)
        redo();
      if (pads[0].path->text() != "/undone" || pads[0].filters.size() != 1 ||
          channel->value() != 5 || presetIndex("undo") < 0 ||
          pads.size() != start.size() + 1)
        return 74;
      for (int i = 0; i < 5; ++i)
        undo();
      if (rowsJson() != start)
        return 75;
      forgetHistory();
      // An edit made in the filter editor reaches the history by itself.
      table->selectRow(0);
      pads[0].filters = {pxs::core::interaction::Stage::remap(0, 1, 0, 0.5)};
      pads[0].wasTimed = false;
      showFilters();
      forgetHistory();
      editor->editStage(
          0, [](auto &stage) { stage.d = 0.4; }, "Edit", {}, true);
      wait(450);
      if (history.count() != 1 || pads[0].filters.at(0).d != 0.4)
        return 81;
      undo();
      if (pads[0].filters.at(0).d != 0.5)
        return 82;
      // Undo and redo stay the window's inside a focused text field.
      for (auto standard : {QKeySequence::Undo, QKeySequence::Redo}) {
        const auto keys = QKeySequence(standard)[0];
        QKeyEvent press(QEvent::ShortcutOverride, keys.key(),
                        keys.keyboardModifiers());
        press.ignore();
        QApplication::sendEvent(pads[0].path, &press);
        if (press.isAccepted())
          return 83;
      }
      pads[0].filters.clear();
      showFilters();
      forgetHistory();
      qInfo() << "Undo + redo OK";
    }
    // Filters over time: the release goes through the chain.
    {
      releaseAll();
      wait(20);
      while (sink.hasPendingDatagrams())
        sink.receiveDatagram();
      auto delay = pxs::core::interaction::Stage::made(pf::Kind::Delay);
      delay.a = 0.1;
      pads[0].filters = {delay};
      send(36);
      if (sink.waitForReadyRead(30))
        return 76;
      wait(150);
      if (!received("/kick", 101))
        return 77;
      send(36, 9, 42);
      wait(150);
      if (!received("/kick", 0))
        return 78;
      // Toggle: one hit on, the next one off.
      releaseAll();
      pads[0].filters = {
          pxs::core::interaction::Stage::made(pf::Kind::Toggle)};
      send(36);
      send(36, 9, 42);
      if (!received("/kick", 127) || sink.waitForReadyRead(50))
        return 79;
      send(36);
      send(36, 9, 42);
      if (!received("/kick", 0))
        return 80;
      releaseAll();
      pads[0].filters.clear();
      voices.stop();
      // The Test button: attack, then 0 after 100 ms, through the filters.
      auto *button = table->cellWidget(0, 0)->findChild<QPushButton *>();
      if (!button || button->text() != "Test")
        return 90;
      pads[0].filters = {pxs::core::interaction::Stage::remap(0, 1, 0, 0.5)};
      QElapsedTimer pressed;
      pressed.start();
      button->click();
      if (!received("/kick", 50) || sink.waitForReadyRead(60))
        return 91;
      wait(100);
      if (!received("/kick", 0) || pressed.elapsed() < 100)
        return 92;
      releaseAll();
      pads[0].filters.clear();
      voices.stop();
      qInfo() << "Filters over time OK";
    }
    // The largest mapping a file may hold goes through project and preset.
    {
      const auto small = rowsJson();
      auto curve = pxs::core::interaction::Stage::made(pf::Kind::Curve);
      curve.curve.clear();
      for (int k = 0; k < 16; ++k) {
        pxs::core::timeline::Key key;
        key.t = k / 15.;
        key.v = k / 15.;
        curve.curve.push_back(key);
      }
      const auto filters = pxs::interaction::interactionFiltersToJson(
          {curve, pxs::core::interaction::Stage::remap(0, 1, 0, 0.5)});
      QJsonArray big;
      for (int i = 0; i < 512; ++i)
        big.append(QJsonArray{i % 128, "/row/" + QString::number(i), i % 128,
                              i % 17, filters, -1});
      load(big);
      const auto expected = rowsJson();
      savePreset("big");
      const auto file = folder + "/big.midiosc";
      if (!saveProject(file))
        return 63;
      load(defaults());
      if (!openProject(file) || rowsJson() != expected)
        return 64;
      load(defaults());
      if (!recallPreset("big") || rowsJson() != expected)
        return 65;
      qInfo() << "512 rows OK" << QFileInfo(file).size() << "bytes";
      doc.forget("big");
      preset = "a";
      load(small);
    }
    // A row with its own input channel leaves the general one.
    pads[0].inChannel->setCurrentIndex(11);
    const auto previousTake = take;
    const int previousDuration = duration;
    send(36);
    if (sink.waitForReadyRead(100))
      return 51;
    rec->click();
    send(36, 10);
    if (!received("/kick", 101))
      return 52;
    send(36, 10, 0);
    if (!received("/kick", 0))
      return 53;
    wait(10);
    stop->click();
    const auto channelTake = jsonTake();
    if (take.size() != 2 || take[0].channel != 10 ||
        !readTake(fileName->toolTip()) || jsonTake() != channelTake)
      return 54;
    load(rowsJson());
    if (pads[0].input(9) != 10 || pads[1].input(9) != 9)
      return 55;
    learning = 0;
    send(36, 3);
    if (pads[0].input(9) != 3)
      return 56;
    learning = 0;
    send(36, 9);
    if (pads[0].inChannel->currentIndex() != 0)
      return 57;
    take = previousTake;
    duration = previousDuration;
    qInfo() << "Input channel per row OK";
    if (qApp->arguments().contains("--portable"))
      return 0;
    mode->setCurrentIndex(1);
    if (!cable) {
      qWarning() << info->text();
      return 7;
    }
    RtMidiIn receiver;
    unsigned i = 0;
    for (; i < receiver.getPortCount(); ++i)
      if (receiver.getPortName(i).find("DrumBridgeTest") != std::string::npos)
        break;
    if (i == receiver.getPortCount())
      return 8;
    receiver.openPort(i);
    play->click();
    wait(100);
    std::vector<unsigned char> bytes;
    receiver.getMessage(&bytes);
    if (bytes != msg::noteOn(16, 36, 101))
      return 9;
    receiver.getMessage(&bytes);
    if (!bytes.empty())
      return 28;
    pads[0].midiChannel->setCurrentIndex(3);
    wait(100);
    receiver.getMessage(&bytes);
    if (bytes != offMessage(16, 36, 42))
      return 10;
    send(38);
    send(38, 9, 0);
    wait(30);
    receiver.getMessage(&bytes);
    if (bytes != msg::noteOn(1, 38, 101))
      return 32;
    receiver.getMessage(&bytes);
    if (bytes != offMessage(1, 38, 0))
      return 33;
    qInfo() << "MIDI channels + held note + export OK";
    pads[0].filters = {pxs::core::interaction::Stage::remap(0, 1, 0, 0.5)};
    send(36);
    send(36, 9, 42);
    wait(30);
    receiver.getMessage(&bytes);
    if (bytes != msg::noteOn(3, 36, 51))
      return 48;
    receiver.getMessage(&bytes);
    if (bytes != offMessage(3, 36, 42))
      return 49;
    pads[0].filters = {pxs::core::interaction::Stage::remap(0, 1, 0, 0)};
    send(36);
    send(36, 9, 42);
    wait(30);
    receiver.getMessage(&bytes);
    if (!bytes.empty())
      return 50;
    pads[0].filters.clear();
    qInfo() << "MIDI filters OK";
    const auto previousMidiTake = take;
    auto drain = [&] {
      std::vector<std::vector<unsigned char>> all;
      for (std::vector<unsigned char> m;;) {
        receiver.getMessage(&m);
        if (m.empty())
          return all;
        all.push_back(m);
      }
    };
    releaseAll();
    wait(30);
    drain();
    auto delayed = pxs::core::interaction::Stage::made(pf::Kind::Delay);
    delayed.a = 0.1;
    pads[0].filters = {delayed};
    send(36);
    wait(10);
    if (!drain().empty())
      return 84;
    wait(150);
    auto got = drain();
    if (got.size() != 1 || got[0] != msg::noteOn(3, 36, 101))
      return 85;
    send(36, 9, 42);
    wait(160);
    got = drain();
    if (got.size() != 1 || got[0] != offMessage(3, 36, 42))
      return 86;
    releaseAll();
    pads[0].filters = {
        pxs::core::interaction::Stage::made(pf::Kind::WeightedAverage)};
    send(36);
    wait(300);
    got = drain();
    if (got.size() < 2 || got[0][0] != 0x92 || got[1][0] != 0xa2)
      return 87;
    send(36, 9, 0);
    wait(900);
    got = drain();
    if (got.empty() || got.back()[0] != 0x82)
      return 88;
    releaseAll();
    pads[0].filters = {pxs::core::interaction::Stage::made(pf::Kind::Toggle)};
    take = {Event{0, 36, 101, 0, 9}, Event{20, 36, 0, 0, 9},
            Event{40, 36, 101, 0, 9}, Event{60, 36, 0, 0, 9}};
    duration = 100;
    const auto exported = midiFile();
    const int on = exported.indexOf(QByteArray::fromHex("92247f"));
    if (on < 0 || exported.indexOf(QByteArray::fromHex("822400"), on) < 0)
      return 89;
    take = previousMidiTake;
    pads[0].filters.clear();
    qInfo() << "MIDI filters over time OK";
    if (qApp->arguments().contains("--full")) {
      mode->setCurrentIndex(0);
      rec->click();
      send(36);
      wait(30200);
      if (duration != limit || transport != Idle || take.size() != 1)
        return 15;
      qInfo() << "30 s OK";
    }
    return 0;
  }
};
int main(int argc, char **argv) {
  QApplication app(argc, argv);
  app.setOrganizationName("PixelStereo");
  // Qt uses the application name in temporary paths. Windows forbids angle
  // brackets.
  app.setApplicationName("Midi-Osc");
  app.setWindowIcon(QIcon(":/assets/midi-osc.png"));
  app.setApplicationDisplayName("Midi<->Osc");
  app.setApplicationVersion(DRUMBRIDGE_VERSION);
  pxs::apply(app, pxs::graphite());
  bool verify = app.arguments().contains("--self-test");
  midi::setClientName(verify ? "DrumBridgeTest" : "Midi<->Osc");
  Bridge bridge(verify);
  if (verify)
    return bridge.verify();
  bridge.show();
  return app.exec();
}
