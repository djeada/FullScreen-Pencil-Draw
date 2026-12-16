#ifndef LATEX_SOURCE_H
#define LATEX_SOURCE_H

#include <QRegularExpression>
#include <QStringList>
#include <functional>

namespace LatexSource {
// $$display$$ (capture 1) or $inline$ (capture 2). As in Pandoc, an inline
// formula may not have a space on just one side, nor be followed by a digit,
// so that prices ("$5 and $10") stay prose. \$ is a literal dollar.
inline const QRegularExpression &mathPattern() {
  static const QRegularExpression pattern(
      R"(\$\$(.+?)\$\$|(?<![\\$])\$)"
      R"(((?=\s)(?:[^$\\]++|\\.)++(?<=\s)|(?!\s)(?:[^$\\]++|\\.)++(?<!\s)))"
      R"(\$(?!\d))",
      QRegularExpression::DotMatchesEverythingOption);
  return pattern;
}

// Escape a plain-text run for use inside KaTeX's \text{...}.
inline QString escapeText(const QString &plain) {
  QString out;
  out.reserve(plain.size());
  for (QChar c : plain) {
    switch (c.unicode()) {
    case '\\':
      out += QStringLiteral("\\textbackslash{}");
      break;
    case '{':
    case '}':
    case '#':
    case '%':
    case '&':
    case '_':
    case '$':
      out += QLatin1Char('\\');
      out += c;
      break;
    case '^':
      out += QStringLiteral("\\textasciicircum{}");
      break;
    case '~':
      out += QStringLiteral("\\textasciitilde{}");
      break;
    default:
      out += c;
    }
  }
  return out;
}

// Match whole math blocks before splitting plain text into layout rows.
// Newlines inside environments such as cases must stay in the math source.
inline QString composeKatexSource(const QString &text) {
  QStringList rows{QString()};
  const auto appendPlain = [&rows](const QString &plain) {
    const QStringList lines = plain.split(QLatin1Char('\n'));
    for (qsizetype i = 0; i < lines.size(); ++i) {
      if (i > 0)
        rows.append(QString());
      if (!lines[i].isEmpty())
        rows.last() +=
            QStringLiteral("\\text{") + escapeText(lines[i]) + QLatin1Char('}');
    }
  };

  qsizetype pos = 0;
  auto it = mathPattern().globalMatch(text);
  while (it.hasNext()) {
    const QRegularExpressionMatch m = it.next();
    if (m.capturedStart() > pos)
      appendPlain(text.mid(pos, m.capturedStart() - pos));
    if (m.captured(1).isEmpty())
      rows.last() += QLatin1Char('{') + m.captured(2) + QLatin1Char('}');
    else
      rows.last() +=
          QStringLiteral("{\\displaystyle ") + m.captured(1) + QLatin1Char('}');
    pos = m.capturedEnd();
  }
  if (pos < text.size())
    appendPlain(text.mid(pos));
  if (rows.size() == 1)
    return rows.first();
  return QStringLiteral("\\begin{array}{l}") +
         rows.join(QStringLiteral(" \\\\ ")) + QStringLiteral("\\end{array}");
}

/// Symbol tables for mathToHtml().
struct MathSymbols {
  /// Text for a command name (no backslash); a null string if unknown.
  std::function<QString(const QString &)> command;
  /// Letter of a math alphabet ("mathbb", ...); a null string if none.
  std::function<QString(const QString &, QChar)> letter;
  /// Italic form of a variable.
  std::function<QString(QChar)> italic;
};

namespace detail {
// Small recursive-descent converter for the subset of TeX that rich text can
// show. Braces nest, so it cannot be done with regular expressions.
class MathParser {
public:
  MathParser(const QString &source, const MathSymbols &symbols)
      : src_(source), symbols_(symbols) {}

  QString parse() {
    QString html;
    while (pos_ < src_.size()) {
      html += sequence(true, 0);
      if (pos_ < src_.size())
        ++pos_; // a stray closing brace
    }
    return html;
  }

private:
  static constexpr int kMaxDepth = 32;

  static QString thin() { return QString(QChar(0x2009)); }

  static QString escape(const QString &text) {
    QString html = text.toHtmlEscaped();
    html.replace(QLatin1Char(' '), QLatin1String("&nbsp;"));
    return html;
  }

  static bool isOperator(const QString &atom) {
    static const QString operators =
        QStringLiteral("=+−×÷±∓≤≥≠≈≡∼⊂⊃⊆⊇∈∉→←↔⇒⇐⇔<>");
    return atom.size() == 1 && operators.contains(atom.at(0));
  }

  // An operator, spaced out when it sits between two operands.
  QString spaced(const QString &atom, const QString &before) const {
    const QString html = atom.toHtmlEscaped();
    if (inScript_ || !isOperator(atom) || before.isEmpty() ||
        before.endsWith(thin()) || before.endsWith(QLatin1Char('(')) ||
        before.endsWith(QLatin1Char(',')))
      return html;
    return thin() + html + thin();
  }

  void skipSpaces() {
    while (pos_ < src_.size() && src_.at(pos_).isSpace())
      ++pos_;
  }

  QString commandName() { // pos_ is just past a backslash
    const qsizetype start = pos_;
    while (pos_ < src_.size() && src_.at(pos_).unicode() < 128 &&
           src_.at(pos_).isLetter())
      ++pos_;
    if (pos_ == start && pos_ < src_.size())
      ++pos_; // a one-symbol command such as \, or \{
    return src_.mid(start, pos_ - start);
  }

  // The argument's source text, braces removed.
  QString rawArgument() {
    skipSpaces();
    if (pos_ >= src_.size())
      return QString();
    if (src_.at(pos_) != QLatin1Char('{')) {
      if (src_.at(pos_) != QLatin1Char('\\'))
        return src_.mid(pos_++, 1);
      const qsizetype start = pos_++;
      commandName();
      return src_.mid(start, pos_ - start);
    }
    const qsizetype start = ++pos_;
    for (int open = 1; pos_ < src_.size(); ++pos_) {
      if (src_.at(pos_) == QLatin1Char('\\'))
        ++pos_;
      else if (src_.at(pos_) == QLatin1Char('{'))
        ++open;
      else if (src_.at(pos_) == QLatin1Char('}') && --open == 0)
        return src_.mid(start, pos_++ - start);
    }
    pos_ = src_.size();
    return src_.mid(start);
  }

  QString convert(const QString &source, bool italic, int depth) const {
    MathParser inner(source, symbols_);
    inner.inScript_ = inScript_;
    QString html;
    while (inner.pos_ < inner.src_.size()) {
      html += inner.sequence(italic, depth);
      if (inner.pos_ < inner.src_.size())
        ++inner.pos_;
    }
    return html;
  }

  // A converted argument, parenthesised unless it is a single term.
  QString term(const QString &source, bool italic, int depth) const {
    static const QRegularExpression single(QStringLiteral(
        "^\\s*((\\\\(sqrt|hat|bar|vec|tilde|math[a-z]+)\\{[^{}]*\\})"
        "|\\\\[A-Za-z]+|[A-Za-z0-9.]+)"
        "(\\s*[\\^_]\\s*(\\{[^{}]*\\}|\\\\[A-Za-z]+|.))*\\s*$"));
    const QString html = convert(source, italic, depth);
    return single.match(source).hasMatch()
               ? html
               : QLatin1Char('(') + html + QLatin1Char(')');
  }

  // Parse up to the end or an unmatched closing brace (left unconsumed).
  QString sequence(bool italic, int depth) {
    QString out;
    while (pos_ < src_.size() && src_.at(pos_) != QLatin1Char('}'))
      atom(out, italic, depth);
    return out;
  }

  void atom(QString &out, bool italic, int depth) {
    const QChar c = src_.at(pos_++);
    if (c.isSpace())
      return; // TeX ignores spaces in math
    if (c == QLatin1Char('{') && depth < kMaxDepth) {
      out += sequence(italic, depth + 1);
      if (pos_ < src_.size())
        ++pos_;
    } else if ((c == QLatin1Char('^') || c == QLatin1Char('_')) &&
               depth < kMaxDepth) {
      const QString tag =
          c == QLatin1Char('^') ? QStringLiteral("sup") : QStringLiteral("sub");
      const bool wasInScript = inScript_;
      inScript_ = true; // operators stay tight in exponents and indices
      const QString content = convert(rawArgument(), italic, depth + 1);
      inScript_ = wasInScript;
      out += QLatin1Char('<') + tag + QLatin1Char('>') + content +
             QLatin1String("</") + tag + QLatin1Char('>');
    } else if (c == QLatin1Char('\\')) {
      command(out, commandName(), italic, depth);
    } else if (c == QLatin1Char('&')) {
      out += QStringLiteral("&nbsp;&nbsp;"); // alignment column
    } else if (c == QLatin1Char('~')) {
      out += QStringLiteral("&nbsp;");
    } else if (c == QLatin1Char('\'')) {
      out += QChar(0x2032);
    } else if (c == QLatin1Char('-')) {
      out += spaced(QString(QChar(0x2212)), out);
    } else if (italic && c.unicode() < 128 && c.isLetter()) {
      out += symbols_.italic(c);
    } else {
      out += spaced(QString(c), out);
    }
  }

  void command(QString &out, const QString &name, bool italic, int depth) {
    if (depth >= kMaxDepth) {
      out += escape(QLatin1Char('\\') + name);
      return;
    }
    static const QStringList upright = {QStringLiteral("text"),
                                        QStringLiteral("textrm"),
                                        QStringLiteral("mbox")};
    if (upright.contains(name)) {
      out += escape(rawArgument());
    } else if (name == QLatin1String("mathrm") ||
               name == QLatin1String("operatorname")) {
      out += convert(rawArgument(), false, depth + 1);
    } else if (name == QLatin1String("textbf")) {
      out +=
          QLatin1String("<b>") + escape(rawArgument()) + QLatin1String("</b>");
    } else if (name == QLatin1String("textit")) {
      out +=
          QLatin1String("<i>") + escape(rawArgument()) + QLatin1String("</i>");
    } else if (name == QLatin1String("mathbf")) {
      out += QLatin1String("<b>") + convert(rawArgument(), false, depth + 1) +
             QLatin1String("</b>");
    } else if (name == QLatin1String("mathit")) {
      out += QLatin1String("<i>") + convert(rawArgument(), false, depth + 1) +
             QLatin1String("</i>");
    } else if (name == QLatin1String("mathbb") ||
               name == QLatin1String("mathcal") ||
               name == QLatin1String("mathfrak")) {
      for (const QChar ch : rawArgument()) {
        const QString mapped = symbols_.letter(name, ch);
        out += mapped.isNull() ? escape(QString(ch)) : mapped;
      }
    } else if (name == QLatin1String("frac") ||
               name == QLatin1String("dfrac") ||
               name == QLatin1String("tfrac")) {
      const QString num = term(rawArgument(), italic, depth + 1);
      const QString den = term(rawArgument(), italic, depth + 1);
      out += num + QChar(0x2044) + den;
    } else if (name == QLatin1String("binom")) {
      const QString n = convert(rawArgument(), italic, depth + 1);
      const QString k = convert(rawArgument(), italic, depth + 1);
      out += QLatin1Char('(') + n + QLatin1String(" choose ") + k +
             QLatin1Char(')');
    } else if (name == QLatin1String("sqrt")) {
      skipSpaces();
      if (pos_ < src_.size() && src_.at(pos_) == QLatin1Char('[')) {
        const qsizetype close = src_.indexOf(QLatin1Char(']'), pos_);
        if (close > 0) {
          out +=
              QLatin1String("<sup>") +
              convert(src_.mid(pos_ + 1, close - pos_ - 1), italic, depth + 1) +
              QLatin1String("</sup>");
          pos_ = close + 1;
        }
      }
      out += QChar(0x221A) + term(rawArgument(), italic, depth + 1);
    } else if (accent(out, name, italic, depth)) {
      return;
    } else if (name == QLatin1String("begin")) {
      const QString environment = rawArgument();
      if (environment == QLatin1String("array"))
        rawArgument(); // column specification
      out += delimiter(environment, true);
    } else if (name == QLatin1String("end")) {
      out += delimiter(rawArgument(), false);
    } else if (name == QLatin1String("\\")) {
      out += QStringLiteral("<br/>");
    } else if (name == QLatin1String(",") || name == QLatin1String(":") ||
               name == QLatin1String(";")) {
      out += thin();
    } else if (name == QLatin1String("!")) {
      return; // negative space
    } else if (name == QLatin1String(" ")) {
      out += QStringLiteral("&nbsp;");
    } else if (name == QLatin1String("|")) {
      out += QChar(0x2016);
    } else if (name.size() == 1 && !name.at(0).isLetter()) {
      out += escape(name); // \{ \} \$ \% \# \_ \&
    } else {
      symbol(out, name);
    }
  }

  void symbol(QString &out, const QString &name) {
    const QString value = symbols_.command(name);
    if (value.isNull()) {
      out += escape(QLatin1Char('\\') + name);
      return;
    }
    // \left. and \right. are invisible delimiters.
    if ((name == QLatin1String("left") || name == QLatin1String("right")) &&
        pos_ < src_.size() && src_.at(pos_) == QLatin1Char('.'))
      ++pos_;
    if (value.size() == 1) {
      out += spaced(value, out);
      return;
    }
    out += escape(value);
    // "sin x", not "sinx".
    if (!value.isEmpty() && value.at(value.size() - 1).isLetter())
      out += thin();
  }

  bool accent(QString &out, const QString &name, bool italic, int depth) {
    static const QStringList names = {
        QStringLiteral("hat"),      QStringLiteral("bar"),
        QStringLiteral("vec"),      QStringLiteral("dot"),
        QStringLiteral("ddot"),     QStringLiteral("tilde"),
        QStringLiteral("overline"), QStringLiteral("underline")};
    static const char16_t marks[] = {0x0302, 0x0304, 0x20D7, 0x0307,
                                     0x0308, 0x0303, 0x0305, 0x0332};
    const qsizetype index = names.indexOf(name);
    if (index < 0)
      return false;
    const QString content = convert(rawArgument(), italic, depth + 1);
    const QChar mark(marks[index]);
    if (!name.endsWith(QLatin1String("line"))) {
      out += content + mark;
      return true;
    }
    // Over/underline: mark every visible character, leaving tags and
    // entities whole.
    for (qsizetype i = 0; i < content.size(); ++i) {
      const QChar ch = content.at(i);
      const QChar closer = ch == QLatin1Char('<')   ? QLatin1Char('>')
                           : ch == QLatin1Char('&') ? QLatin1Char(';')
                                                    : QChar();
      if (!closer.isNull()) {
        const qsizetype end = content.indexOf(closer, i);
        out += content.mid(i, end - i + 1);
        if (ch == QLatin1Char('&'))
          out += mark;
        i = end;
        continue;
      }
      out += ch;
      if (!ch.isHighSurrogate())
        out += mark;
    }
    return true;
  }

  static QString delimiter(const QString &environment, bool opening) {
    if (environment == QLatin1String("pmatrix"))
      return opening ? QStringLiteral("(") : QStringLiteral(")");
    if (environment == QLatin1String("bmatrix"))
      return opening ? QStringLiteral("[") : QStringLiteral("]");
    if (environment == QLatin1String("vmatrix"))
      return QStringLiteral("|");
    if (environment == QLatin1String("Bmatrix"))
      return opening ? QStringLiteral("{") : QStringLiteral("}");
    if (environment == QLatin1String("cases"))
      return opening ? QStringLiteral("{ ") : QString();
    return QString();
  }

  const QString src_;
  const MathSymbols &symbols_;
  qsizetype pos_ = 0;
  bool inScript_ = false;
};
} // namespace detail

/// Rich text for one formula (without its $ delimiters), for builds without
/// KaTeX.
inline QString mathToHtml(const QString &math, const MathSymbols &symbols) {
  return detail::MathParser(math, symbols).parse();
}
} // namespace LatexSource

#endif // LATEX_SOURCE_H
