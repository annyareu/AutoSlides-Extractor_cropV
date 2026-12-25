#pragma once
#include "settingsstore.h"
#include "uilanguage.h"
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QSaveFile>
#include <QStringList>
#include <functional>
#include <map>
#include <vector>

namespace Editor {

// Human-readable JSON hotkey configuration modeled after rd_keys.json.
// Users edit editor_keys.json next to settings.ini to customize editor shortcuts.
class HotkeyConfig final {
public:
    struct Entry {
        QString id;
        QString defaultKey;
        QString description;
    };

    static const std::vector<Entry>& defaults() {
        static const std::vector<Entry> list = {
            {"toggle_play",      "Space",      "play / pause"},
            {"play",             "",           "play"},
            {"pause",            "",           "pause"},
            {"add_marker",       "M",          "add marker"},
            {"delete_marker",    "Delete",     "remove selected marker"},
            {"keep_fragment",    "S",          "keep selected fragment"},
            {"cut_fragment",     "D",          "cut selected fragment"},
            {"next_marker",      "Tab",        "next marker"},
            {"prev_marker",      "Shift+Tab",  "previous marker"},
            {"prev_keyframe",    "Left",       "previous keyframe (if indexed)"},
            {"next_keyframe",    "Right",      "next keyframe (if indexed)"},
            {"prev_frame",       "Ctrl+Left",  "move back one nominal frame"},
            {"next_frame",       "Ctrl+Right", "move forward one nominal frame"},
            {"jump_back_10s",    "Shift+Left", "jump back 10 s"},
            {"jump_forward_10s", "Shift+Right","jump forward 10 s"},
            {"start",            "Home",       "start"},
            {"end",              "End",        "end"},
            {"undo",             "Ctrl+Z",     "undo"},
            {"redo",             "Ctrl+Y",     "redo"},
            {"save_apply",       "Ctrl+S",     "apply edits"},
            {"save_export",      "Ctrl+E",     "save video dialog"},
            {"zoom_in",          "+",          "zoom in"},
            {"zoom_out",         "-",          "zoom out"},
            {"help",             "F1",         "keyboard shortcuts"},
        };
        return list;
    }

    static QString filePath() {
        return QFileInfo(SettingsStore::filePath()).absoluteDir().filePath(QStringLiteral("editor_keys.json"));
    }

    HotkeyConfig() {
        for (const auto& entry : defaults()) {
            keys_[entry.id] = entry.defaultKey;
        }
        load();
    }

    QKeySequence sequence(const QString& id) const {
        const auto it = keys_.find(id);
        if (it == keys_.end() || it->second.trimmed().isEmpty()) return {};
        return QKeySequence::fromString(it->second.trimmed(), QKeySequence::PortableText);
    }

    QString label(const QString& id) const {
        const auto it = keys_.find(id);
        return it == keys_.end() ? QString() : it->second.trimmed();
    }

    QString helpText() const {
        QStringList lines;
        for (const auto& entry : defaults()) {
            const QString key = label(entry.id);
            if (key.isEmpty()) continue;
            lines.append(QStringLiteral("%1 — %2").arg(key, UILanguage::text(entry.description)));
        }
        lines.append(UILanguage::text("Shift + drag on timeline — select range"));
        return lines.join(QLatin1Char('\n'));
    }

    void load() {
        QString path = filePath();
        if (!QFileInfo::exists(path)) {
            const QString appCopy = QCoreApplication::applicationDirPath() + QStringLiteral("/resources/editor_keys.json");
            if (QFileInfo::exists(appCopy)) path = appCopy;
            else return;
        }
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return;
        QJsonParseError err{};
        const auto doc = QJsonDocument::fromJson(file.readAll(), &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) return;
        const auto obj = doc.object();
        for (const auto& entry : defaults()) {
            if (obj.contains(entry.id) && obj.value(entry.id).isString()) {
                keys_[entry.id] = obj.value(entry.id).toString().trimmed();
            }
        }
    }

    bool saveDefaultsIfMissing() const {
        const QString path = filePath();
        if (QFileInfo::exists(path)) return true;
        QJsonObject obj;
        obj.insert(QStringLiteral("_comment"),
            QStringLiteral("AutoSlides Extractor Video Editor hotkeys. Edit key strings using standard Qt names (empty string disables)."));
        for (const auto& entry : defaults()) {
            obj.insert(entry.id, keys_.at(entry.id));
        }
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly)) return false;
        const auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
        return out.write(bytes) == bytes.size() && out.commit();
    }

private:
    std::map<QString, QString> keys_;
};

// The modal editor owns its editing shortcuts. Intercepting the keyboard
// before Qt's default button/focus processing also works in offscreen tests
// and keeps Space, M, S, D and the arrows consistent when a button is focused.
class Hotkeys final : public QObject {
public:
    explicit Hotkeys(QDialog& dialog) : QObject(&dialog), dialog_(&dialog) {
        qApp->installEventFilter(this);
    }
    ~Hotkeys() override { qApp->removeEventFilter(this); }
    void bind(const QKeySequence& sequence, std::function<void()> action, bool repeat=false) {
        if (sequence.count()!=1) return;
        bindings_[sequence[0].toCombined()]={std::move(action),repeat};
    }
protected:
    bool eventFilter(QObject* object,QEvent* event) override {
        const auto type=event->type();
        if (type!=QEvent::KeyPress && type!=QEvent::ShortcutOverride) return false;
        if (QApplication::activeModalWidget()!=dialog_) return false;
        auto* widget=qobject_cast<QWidget*>(object);
        if (!widget || widget->window()!=dialog_) return false;
        auto* key=static_cast<QKeyEvent*>(event);
        // Num +/- and normal +/- mean the same thing. Shift is still
        // meaningful for navigation, except on keyboards using Shift+Plus.
        auto mods=key->modifiers() & ~Qt::KeypadModifier;
        int code=key->key();
        if(code==Qt::Key_Backtab) {code=Qt::Key_Tab;mods|=Qt::ShiftModifier;}
        if(code==Qt::Key_Plus) mods &= ~Qt::ShiftModifier;
        auto found=bindings_.find(code|int(mods));
        if (found==bindings_.end()) return false;
        key->accept();
        if(type==QEvent::KeyPress && (!key->isAutoRepeat() || found->second.repeat))
            found->second.action();
        return true;
    }
private:
    struct Binding {std::function<void()> action; bool repeat=false;};
    QDialog* dialog_;
    std::map<int,Binding> bindings_;
};
}
