#include "../src/widgets/latex_source.h"
#include <QMap>
#include <QTest>

namespace {
// A few entries are enough to exercise the parser; the real tables live in
// latex_text_item.cpp.
QString html(const QString &math) {
  static const LatexSource::MathSymbols symbols = {
      [](const QString &name) {
        static const QMap<QString, QString> table = {
            {"pi", "π"},    {"alpha", "α"}, {"sum", "∑"}, {"to", "→"},
            {"sin", "sin"}, {"left", ""},   {"right", ""}};
        return table.contains(name) ? table.value(name) : QString();
      },
      [](const QString &alphabet, QChar ch) {
        return alphabet == "mathbb" && ch == 'R' ? QString("ℝ") : QString();
      },
      [](QChar ch) { return QString(ch); }}; // upright, to keep tests legible
  return LatexSource::mathToHtml(math, symbols)
      .replace(QChar(0x2009), QLatin1Char(' '));
}
} // namespace

class TestLatexSource : public QObject {
  Q_OBJECT
private slots:
  void pricesAreNotFormulas_data() {
    QTest::addColumn<QString>("text");
    QTest::newRow("two prices") << "It costs $5 and $10 today";
    QTest::newRow("list") << "$5, $10, $20";
    QTest::newRow("range") << "from $5-$10";
    QTest::newRow("escaped") << "\\$x\\$";
  }
  void pricesAreNotFormulas() {
    QFETCH(QString, text);
    QVERIFY2(!LatexSource::mathPattern().match(text).hasMatch(),
             qPrintable(text));
  }

  void inlineFormulasStillMatch() {
    for (const QString &text : {"$x$", "$x^2 + y$.", "$ x $", "a$b$c", "$\\$5$",
                                "$\n x \n$", "($n$)"})
      QVERIFY2(LatexSource::mathPattern().match(text).hasMatch(),
               qPrintable(text));
  }

  void fallbackHandlesNestedBraces() {
    QCOMPARE(html("e^{i\\pi}"), QString("e<sup>iπ</sup>"));
    QCOMPARE(html("\\frac{x^{2}}{\\sqrt{y+1}}"),
             QString("x<sup>2</sup>⁄√(y + 1)"));
    QCOMPARE(html("\\frac{a+b}{2}"), QString("(a + b)⁄2"));
    QCOMPARE(html("x_{n_1}"), QString("x<sub>n<sub>1</sub></sub>"));
  }

  void fallbackKeepsFormattingTagsIntact() {
    // The italic pass used to turn <b> into literal text.
    QCOMPARE(html("\\mathbf{v} \\textit{a b}"),
             QString("<b>v</b><i>a&nbsp;b</i>"));
  }

  void fallbackHandlesSpacingEscapesAndDelimiters() {
    QCOMPARE(html("a\\,b \\{c\\} \\left. d \\right)"), QString("a b{c}d)"));
    QCOMPARE(html("\\sin x = -1"), QString("sin x = −1"));
    QCOMPARE(html("a<b"), QString("a &lt; b"));
    QCOMPARE(html("\\mathbb{R}"), QString("ℝ"));
    QCOMPARE(html("\\begin{pmatrix} a & b \\\\ c \\end{pmatrix}"),
             QString("(a&nbsp;&nbsp;b<br/>c)"));
    QCOMPARE(html("\\nosuch{x}"), QString("\\nosuchx"));
  }

  void fallbackSurvivesMalformedInput() {
    for (const QString &math :
         {QString("\\frac{"), QString("}}}^"), QString("x_"),
          QString("\\sqrt["), QString("\\"), QString(5000, '{'),
          QString("^{").repeated(2000), QString("\\hat").repeated(2000)})
      html(math); // no crash or runaway recursion
  }

  void multilineDisplayMath() {
    const QString math =
        QStringLiteral("\n\\begin{cases}\n"
                       "0 & x\\leq 0 \\\\\n"
                       "\\frac{100-x}{100} & 0\\leq x\\leq 100 \\\\\n"
                       "0 & 100\\leq x\n\\end{cases}\n");
    QCOMPARE(LatexSource::composeKatexSource("$$" + math + "$$"),
             "{\\displaystyle " + math + "}");
  }

  void simpleDisplayMath() {
    const QString math = "\nf(x,y) \\leftarrow \\text{mapping}\n";
    QCOMPARE(LatexSource::composeKatexSource("$$" + math + "$$"),
             "{\\displaystyle " + math + "}");
  }

  void multipleBlocksAndPlainText() {
    QCOMPARE(LatexSource::composeKatexSource(
                 "$$\nx^2\n$$\np[i,j] = f(i,j)\n\n$$\n\\hat{f}(x,y)\n$$"),
             QString("\\begin{array}{l}{\\displaystyle \nx^2\n} \\\\ "
                     "\\text{p[i,j] = f(i,j)} \\\\  \\\\ "
                     "{\\displaystyle \n\\hat{f}(x,y)\n}\\end{array}"));
  }

  void inlineAndSingleLineDisplayMath() {
    QCOMPARE(LatexSource::composeKatexSource("a $x^2$ and $$y^2$$"),
             QString("\\text{a }{x^2}\\text{ and }{\\displaystyle y^2}"));
  }

  void plainTextEscapingAndRows() {
    QCOMPARE(LatexSource::composeKatexSource("a & {b}\n$x$\n"),
             QString("\\begin{array}{l}\\text{a \\& \\{b\\}} \\\\ {x}"
                     " \\\\ \\end{array}"));
  }

  void displayDelimitersAreFullyConsumed() {
    const auto match = LatexSource::mathPattern().match("$$\nx\n$$");
    QVERIFY(match.hasMatch());
    QCOMPARE(match.captured(), QString("$$\nx\n$$"));
    QCOMPARE(match.captured(1), QString("\nx\n"));
    QVERIFY(!LatexSource::mathPattern().match("plain text").hasMatch());
  }
};

QTEST_APPLESS_MAIN(TestLatexSource)
#include "test_latex_source.moc"
