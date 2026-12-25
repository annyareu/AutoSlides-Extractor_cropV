#include "uilanguage.h"
#include "settingsstore.h"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QGroupBox>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLibraryInfo>
#include <QLocale>
#include <QPointer>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTranslator>
#include <algorithm>

namespace {
constexpr auto preference = "ui/language";

struct Pattern {
    QString prefix;
    QRegularExpression expression;
    QString translation;
    QList<int> arguments;
};

class Dictionary final : public QTranslator {
public:
    explicit Dictionary(QApplication& app) : QTranslator(&app)
    {
        loadFile(QStringLiteral(":/translations/ru.json"));
        loadFile(QCoreApplication::applicationDirPath() + "/translations/ru.json");
        loadFile(QCoreApplication::applicationDirPath() + "/resources/translations/ru.json");
        // System Qt catalog covers standard file dialogs and context menus
        // when installed. Our JSON also carries the common standard buttons.
        if (!qt.load("qtbase_ru", QCoreApplication::applicationDirPath() + "/translations"))
            (void)qt.load("qtbase_ru", QLibraryInfo::path(QLibraryInfo::TranslationsPath));
        for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
            const QString& source = it.key();
            if ((source.endsWith(' ') || source.startsWith(' ')) && source.size() > 5
                && !source.contains('%'))
                fragments.append(source);
            if (!source.contains('%')) continue;
            auto tokens = placeholder.globalMatch(source);
            QString regex;
            Pattern pattern;
            qsizetype start = 0;
            while (tokens.hasNext()) {
                const auto token = tokens.next();
                const auto literal = source.mid(start, token.capturedStart() - start);
                if (start == 0) pattern.prefix = literal;
                regex += QRegularExpression::escape(literal) + "(.+?)";
                pattern.arguments.append(token.captured(1).toInt());
                start = token.capturedEnd();
            }
            // Avoid matching arbitrary filenames, times, or number-only lines.
            if (start == 0 || !source.contains(QRegularExpression("[A-Za-z]{2}"))) continue;
            regex += QRegularExpression::escape(source.mid(start));
            pattern.expression.setPattern(QRegularExpression::anchoredPattern(regex));
            pattern.translation = it.value();
            patterns.append(pattern);
        }
        // Prefer a complete message over a generic prefix such as "Error: %1".
        std::sort(patterns.begin(), patterns.end(), [](const auto& a, const auto& b) {
            return a.expression.pattern().size() > b.expression.pattern().size();
        });
        std::sort(fragments.begin(), fragments.end(), [](const auto& a, const auto& b) {
            return a.size() > b.size();
        });
    }

    bool isEmpty() const override { return entries.isEmpty(); }

    QString translate(const char* context, const char* source, const char* comment, int n) const override
    {
        const auto key = QString::fromUtf8(source);
        if (entries.contains(key)) return entries.value(key);
        if (qstrcmp(context, "AutoSlides") == 0) return {};
        const auto result = qt.translate(context, source, comment, n);
        if (!result.isNull()) return result;
        if (key.contains('&')) {
            auto plain = key;
            plain.remove('&');
            return entries.value(plain);
        }
        return {};
    }

    QString format(const QString& source, int depth = 0) const
    {
        if (entries.contains(source)) return entries.value(source);
        if (depth > 1 || source.isEmpty() || source.size() > 4096) return source;
        for (const auto& pattern : patterns) {
            if (!source.startsWith(pattern.prefix)) continue;
            const auto matched = pattern.expression.match(source);
            if (!matched.hasMatch()) continue;
            auto result = pattern.translation;
            auto tokens = placeholder.globalMatch(pattern.translation);
            qsizetype delta = 0;
            while (tokens.hasNext()) {
                const auto token = tokens.next();
                const auto index = pattern.arguments.indexOf(token.captured(1).toInt());
                if (index < 0) continue;
                const auto value = format(matched.captured(index + 1), depth + 1);
                result.replace(token.capturedStart() + delta, token.capturedLength(), value);
                delta += value.size() - token.capturedLength();
            }
            return result;
        }
        for (const auto& key : fragments) {
            if (key.endsWith(' ') && source.startsWith(key))
                return entries.value(key) + format(source.mid(key.size()), depth + 1);
            if (key.startsWith(' ') && source.endsWith(key))
                return format(source.left(source.size() - key.size()), depth + 1) + entries.value(key);
        }
        return source;
    }

private:
    void loadFile(const QString& path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return;
        const auto object = QJsonDocument::fromJson(file.readAll()).object();
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (it.key().isEmpty() || it.value().toString().isEmpty()) continue;
            entries.insert(it.key(), it.value().toString());
            if (it.key().endsWith('\n') && it.value().toString().endsWith('\n'))
                entries.insert(it.key().chopped(1), it.value().toString().chopped(1));
        }
    }

    QTranslator qt;
    QHash<QString, QString> entries;
    QRegularExpression placeholder{QStringLiteral("%([1-9][0-9]?)")};
    QList<Pattern> patterns;
    QStringList fragments;
};

QPointer<Dictionary> dictionary;

// The main window stays alive across language changes. Cache only the
// application-owned captions, never a user's path, queue item or input.
QString caption(QObject* owner, const QByteArray& name, const QString& current)
{
    auto source = owner->property(name.constData());
    if (!source.isValid()) {
        source = current;
        owner->setProperty(name.constData(), source);
    }
    return UILanguage::text(source.toString());
}
}

bool UILanguage::russian()
{
    return !dictionary.isNull();
}

void UILanguage::install(QApplication& app, QString language)
{
    if (language.isEmpty()) {
        QSettings settings(SettingsStore::filePath(), QSettings::IniFormat);
        language = settings.value(preference).toString();
        if (language != "en" && language != "ru")
            language = QLocale::system().language() == QLocale::Russian ? "ru" : "en";
    }
    if (language == "ru" && !dictionary) {
        dictionary = new Dictionary(app);
        if (!app.installTranslator(dictionary)) delete dictionary.data();
    } else if (language != "ru" && dictionary) {
        app.removeTranslator(dictionary);
        delete dictionary.data();
    }
}

bool UILanguage::toggle()
{
    const bool target = !russian();
    install(*qApp, target ? "ru" : "en");
    if (russian() != target) return false;
    QSettings settings(SettingsStore::filePath(), QSettings::IniFormat);
    settings.setValue(preference, target ? "ru" : "en");
    return SettingsStore::sync(settings);
}

QString UILanguage::message(const QString& source)
{
    if (!dictionary) return source;
    if (source.contains('\n')) {
        const auto whole = text(source);
        if (whole != source) return whole;
    }
    auto lines = source.split('\n');
    for (auto& line : lines) line = dictionary->format(line);
    return lines.join('\n');
}

void UILanguage::refresh(QWidget* mainWindow)
{
    for (auto* widget : mainWindow->findChildren<QWidget*>()) {
        if (widget->objectName() == "uiLanguage") continue;
        if (!widget->toolTip().isEmpty())
            widget->setToolTip(caption(widget, "_aseTip", widget->toolTip()));
        if (auto* group = qobject_cast<QGroupBox*>(widget))
            group->setTitle(caption(group, "_aseTitle", group->title()));
        if (auto* button = qobject_cast<QAbstractButton*>(widget))
            button->setText(caption(button, "_aseButton", button->text()));
        if (auto* label = qobject_cast<QLabel*>(widget); label && !label->property("_aseDynamic").toBool())
            label->setText(caption(label, "_aseLabel", label->text()));
        if (auto* combo = qobject_cast<QComboBox*>(widget); combo && combo->objectName() == "captureMode") {
            const QSignalBlocker block(combo);
            for (int i = 0; i < combo->count(); ++i)
                combo->setItemText(i, caption(combo, "_aseMode" + QByteArray::number(i), combo->itemText(i)));
        }
        if (auto* table = qobject_cast<QTableWidget*>(widget)) {
            for (int i = 0; i < table->columnCount(); ++i) {
                if (auto* item = table->horizontalHeaderItem(i))
                    item->setText(caption(table, "_aseHeader" + QByteArray::number(i), item->text()));
            }
        }
    }
}
