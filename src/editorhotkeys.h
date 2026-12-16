#pragma once
#include <QApplication>
#include <QDialog>
#include <QKeyEvent>
#include <QKeySequence>
#include <functional>
#include <map>

namespace Editor {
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
