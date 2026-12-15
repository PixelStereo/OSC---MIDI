#include <Fields.h>
#include <QtNetwork>
#include <QtWidgets>
#include <RtMidi.h>
#include <cmath>
#include <pxs/Midi.h>
#include <pxs/Status.h>
#include <pxs/Theme.h>
#include <pxs/core/osc/codec.h>
namespace osc = pxs::core::osc;
namespace midi = pxs::midi;
namespace msg = pxs::core::midi;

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
  QCheckBox *filter = new QCheckBox("Filtrer les répétitions (change)");
  QLabel *state = pxs::pill(""), *info = new QLabel;
  QTableWidget *table = new QTableWidget(0, 6);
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
    }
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
  void hit(Pad &p, int v, bool test = false, int releaseVelocity = 0) {
    if (v && !test && filter->isChecked() && p.last == v)
      return;
    p.meter->setValue(v);
    if (mode->currentIndex() == 0) {
      QHostAddress ip(host->text().trimmed() == "localhost"
                          ? "127.0.0.1"
                          : host->text().trimmed());
      QString a = p.path->text().trimmed();
      if (ip.isNull() || !a.startsWith('/') || a.contains(' ')) {
        info->setText("Vérifie l’IP et le chemin OSC");
        return;
      }
      auto bytes = osc::encode({a.toStdString(), "i", {int32_t(v)}});
      if (output.writeDatagram(reinterpret_cast<const char *>(bytes.data()),
                               bytes.size(), ip, dest->value()) < 0) {
        info->setText(output.errorString());
        return;
      }
      info->setText(QString("OSC   %1   %2").arg(a).arg(v));
    } else {
      if (!cable) {
        info->setText("Sortie MIDI indisponible");
        return;
      }
      int n = p.out->value(), c = p.channel(mch->value()), k = 128 * c + n;
      if (v) {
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
    if (!test)
      p.last = v;
  }

  struct Event {
    int ms, n, v;
    int releaseVelocity = 0;
  };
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
      if (e.releaseVelocity)
        a.append(e.releaseVelocity);
      rows.append(a);
    }
    return QJsonDocument(QJsonObject{{"format", "DrumBridge.take"},
                                     {"durationMs", duration},
                                     {"events", rows}})
        .toJson(QJsonDocument::Compact);
  }
  QByteArray midiFile() const {
    // Format 0, 500 ticks per beat at 120 BPM gives one tick per ms.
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
    for (const auto &e : take) {
      auto writeNote = [&](int c, int n) {
        delta(e.ms);
        track.append(char((e.v ? 0x90 : 0x80) | (c - 1)));
        track.append(char(n));
        track.append(char(e.v ? e.v : e.releaseVelocity));
      };
      bool mapped = false;
      for (const auto &pad : pads)
        if (pad.in->value() == e.n) {
          writeNote(pad.channel(mch->value()), pad.out->value());
          mapped = true;
        }
      if (!mapped)
        writeNote(mch->value(), e.n);
    }
    delta(duration);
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
      if (a.size() == 4) {
        e.releaseVelocity = a[3].toInt(-1);
        if (e.v != 0 || e.releaseVelocity < 0 || e.releaseVelocity > 127)
          return false;
      } else if (a.size() != 3)
        return false;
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
  void route(int n, int v, int releaseVelocity = 0) {
    for (auto &p : pads)
      if (p.in->value() == n)
        hit(p, v, false, releaseVelocity);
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
          route(e.n, e.v, e.releaseVelocity);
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
        if (arg(0) != channel->value() || n < 0 || n > 127)
          continue;
        if (transport == Recording) {
          int t = int(clock.elapsed());
          if (t < limit)
            pending.append(Event{t, n, v, rv});
          else
            finish();
        }
        if (learning >= 0 && v) {
          pads[learning].in->setValue(n);
          learning = -1;
          info->setText("Note apprise • " + QString::number(n));
          continue;
        }
        route(n, v, rv);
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
    table->setCellWidget(i, 0, centered(p.in));
    table->setCellWidget(i, 1, centered(p.path));
    table->setCellWidget(i, 2, centered(p.out));
    table->setCellWidget(i, 3, centered(p.midiChannel));
    table->setCellWidget(i, 4, centered(p.meter));
    table->setCellWidget(i, 5, centered(test));
    pads.append(p);
    auto testNote = [this, test](int velocity) {
      for (int j = 0; j < pads.size(); ++j)
        if (table->cellWidget(j, 5)->isAncestorOf(test))
          hit(pads[j], velocity, true);
    };
    connect(test, &QPushButton::pressed, this, [testNote] { testNote(100); });
    connect(test, &QPushButton::released, this, [testNote] { testNote(0); });
    connect(p.in, &QSpinBox::valueChanged, this, [this] { reset(); });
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
  }
  QByteArray save() {
    QJsonArray rows;
    for (auto &p : pads)
      rows.append(QJsonArray{p.in->value(), p.path->text(), p.out->value(),
                             p.midiChannel->currentIndex()});
    return QJsonDocument(rows).toJson();
  }
  void file(bool write) {
    QString f = write ? QFileDialog::getSaveFileName(
                            this, "Exporter", "Drums.json", "JSON (*.json)")
                      : QFileDialog::getOpenFileName(this, "Importer", {},
                                                     "JSON (*.json)");
    if (f.isEmpty())
      return;
    if (write) {
      QSaveFile out(f);
      auto bytes = save();
      if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() ||
          !out.commit())
        info->setText("Échec de l’écriture");
      return;
    }
    QFile in(f);
    if (!in.open(QIODevice::ReadOnly)) {
      info->setText(in.errorString());
      return;
    }
    auto d = QJsonDocument::fromJson(in.readAll());
    bool valid = d.isArray() && d.array().size() <= 512;
    for (auto v : d.array()) {
      auto a = v.toArray();
      valid &= (a.size() == 3 || (a.size() == 4 && a.at(3).toInt(-1) >= 0 &&
                                  a.at(3).toInt() <= 16)) &&
               a.at(1).toString().startsWith('/') && a.at(0).toInt(-1) >= 0 &&
               a.at(0).toInt() <= 127 && a.at(2).toInt(-1) >= 0 &&
               a.at(2).toInt() <= 127;
    }
    if (valid)
      load(d.array());
    else
      info->setText("Mapping invalide");
  }

public:
  Bridge(bool testing) : testMode(testing) {
    setWindowTitle(QApplication::applicationDisplayName());
    resize(918, 884);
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
    button(top, "Importer le mapping", [this] { file(false); });
    button(top, "Exporter le mapping", [this] { file(true); });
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
    connect(filter, &QCheckBox::toggled, this, [this] { reset(); });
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
        {"Note IN", "Adresse OSC", "Note OUT", "Canal MIDI", "Vélocité", ""});
    table->verticalHeader()->hide();
    table->verticalHeader()->setDefaultSectionSize(34);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table->setColumnWidth(3, 108);
    table->setColumnWidth(4, 142);
    table->setColumnWidth(5, 78);
    table->setShowGrid(false);
    layout->addWidget(table);
    auto bar = row();
    button(bar, "+ Ligne", [this] {
      add({60, "/note", 60});
      table->scrollToBottom();
    });
    button(bar, "− Ligne", [this] {
      int i = table->currentRow();
      if (i >= 0) {
        learning = -1;
        pads.removeAt(i);
        table->removeRow(i);
      }
    });
    button(bar, "Learn", [this] {
      learning = learning < 0 ? table->currentRow() : -1;
      info->setText(learning < 0 ? "Sélectionne une ligne"
                                 : "En attente d’une frappe…");
    });
    bar->addStretch();
    bar->addWidget(filter);
    auto bottom = row();
    bottom->addWidget(info, 1);
    button(bottom, "Relâcher les notes", [this] {
      if (!mode->currentIndex())
        for (auto &p : pads)
          if (p.meter->value() > 0)
            hit(p, 0, true);
      silence();
    });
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
      filter->setChecked(settings.value("filter", false).toBool());
    }
    load(!testing && settings.contains("rows")
             ? QJsonDocument::fromJson(settings.value("rows").toByteArray())
                   .array()
             : defaults());
    change(0);
    auto retry = new QTimer(this);
    connect(retry, &QTimer::timeout, this, [this] {
      if (input.state() != QAbstractSocket::BoundState)
        bind();
    });
    if (!testing)
      retry->start(1500);
    bind();
  }
  ~Bridge() {
    release();
    if (testMode)
      return;
    settings.setValue("rows", save());
    settings.setValue("port", port->value());
    settings.setValue("address", address->text());
    settings.setValue("channel", channel->value());
    settings.setValue("host", host->text());
    settings.setValue("dest", dest->value());
    settings.setValue("mch", mch->value());
    settings.setValue("filter", filter->isChecked());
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
    filter->setChecked(true);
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
    filter->setChecked(false);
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
    filter->setChecked(true);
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
    load(QJsonDocument::fromJson(save()).array());
    if (pads[1].channel(10) != 1 || pads[2].channel(10) != 10 ||
        !midiFile().contains(QByteArray::fromHex("9f2465")) ||
        !midiFile().contains(QByteArray::fromHex("8f242a")))
      return 31;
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
