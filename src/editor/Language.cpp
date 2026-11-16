#include "Language.h"

#include <QFileInfo>
#include <QHash>

namespace {

using RE = QRegularExpression;

RE re(const QString &p, RE::PatternOptions o = RE::NoPatternOption)
{
    return RE(p, o);
}

QString words(const QStringList &w)
{
    return QStringLiteral("\\b(?:") + w.join(QLatin1Char('|')) + QStringLiteral(")\\b");
}

const QString numberPattern = QStringLiteral(
    "\\b(?:0[xX][0-9a-fA-F']+|0[bB][01']+|\\d[\\d']*(?:\\.\\d+)?(?:[eE][+-]?\\d+)?)[uUlLfFn]*\\b");

const QString dqString = QStringLiteral("\"(?:[^\"\\\\]|\\\\.)*(?:\"|\\\\?$)");
const QString sqString = QStringLiteral("'(?:[^'\\\\]|\\\\.)*(?:'|\\\\?$)");

LanguageDefinition cFamily(const QString &name, bool cpp)
{
    LanguageDefinition d;
    d.name = name;
    d.lineComment = QStringLiteral("//");

    QStringList kw = {"auto", "break", "case", "const", "continue", "default", "do", "else", "enum", "extern",
                      "for", "goto", "if", "inline", "register", "restrict", "return", "sizeof", "static",
                      "struct", "switch", "typedef", "union", "volatile", "while"};
    QStringList types = {"void", "char", "short", "int", "long", "float", "double", "signed", "unsigned",
                         "size_t", "ssize_t", "int8_t", "int16_t", "int32_t", "int64_t", "uint8_t", "uint16_t",
                         "uint32_t", "uint64_t", "bool", "FILE", "NULL"};
    if (cpp) {
        kw += {"alignas", "alignof", "asm", "catch", "class", "concept", "consteval", "constexpr", "constinit",
               "const_cast", "co_await", "co_return", "co_yield", "decltype", "delete", "dynamic_cast", "explicit",
               "export", "false", "final", "friend", "mutable", "namespace", "new", "noexcept", "nullptr",
               "operator", "override", "private", "protected", "public", "reinterpret_cast", "requires",
               "static_assert", "static_cast", "template", "this", "thread_local", "throw", "true", "try",
               "typeid", "typename", "using", "virtual", "Q_OBJECT", "signals", "slots", "emit", "foreach"};
        types += {"wchar_t", "char8_t", "char16_t", "char32_t", "string", "vector", "map", "set", "unique_ptr",
                  "shared_ptr", "QString", "QObject", "QWidget", "std"};
    }
    d.rules.append({re(words(types)), TokenRole::Type});
    d.rules.append({re(words(kw)), TokenRole::Keyword});
    d.rules.append({re(QStringLiteral("\\b[A-Z][A-Za-z0-9]*(?=\\s*[&*]?\\s+[&*]?\\w)")), TokenRole::Type});
    d.rules.append({re(QStringLiteral("\\b[A-Za-z_]\\w*(?=\\s*\\()")), TokenRole::Function});
    d.rules.append({re(numberPattern), TokenRole::Number});
    d.rules.append({re(QStringLiteral("^\\s*#\\s*[A-Za-z_]+")), TokenRole::Preprocessor});
    d.rules.append({re(QStringLiteral("^\\s*#\\s*include\\s*(<[^>\\n]*>)"), RE::NoPatternOption), TokenRole::String, 1});

    d.delimited.append({re(QStringLiteral("//[^\\n]*")), {}, TokenRole::Comment});
    d.delimited.append({re(QStringLiteral("/\\*")), re(QStringLiteral("\\*/")), TokenRole::Comment});
    if (cpp)
        d.delimited.append({re(QStringLiteral("R\"([^(\\s]*)\\(")), re(QStringLiteral("\\)[^\"\\s]*\"")), TokenRole::String});
    d.delimited.append({re(dqString), {}, TokenRole::String});
    d.delimited.append({re(sqString), {}, TokenRole::String});
    return d;
}

LanguageDefinition python()
{
    LanguageDefinition d;
    d.name = QStringLiteral("Python");
    d.lineComment = QStringLiteral("#");
    d.rules.append({re(words({"False", "None", "True", "and", "as", "assert", "async", "await", "break", "class",
                              "continue", "def", "del", "elif", "else", "except", "finally", "for", "from",
                              "global", "if", "import", "in", "is", "lambda", "nonlocal", "not", "or", "pass",
                              "raise", "return", "try", "while", "with", "yield", "match", "case"})),
                    TokenRole::Keyword});
    d.rules.append({re(words({"int", "str", "float", "bool", "list", "dict", "set", "tuple", "bytes", "object",
                              "print", "len", "range", "type", "isinstance", "self", "cls", "super", "open"})),
                    TokenRole::Type});
    d.rules.append({re(QStringLiteral("\\b[A-Za-z_]\\w*(?=\\s*\\()")), TokenRole::Function});
    d.rules.append({re(QStringLiteral("^\\s*@[\\w.]+")), TokenRole::Preprocessor});
    d.rules.append({re(numberPattern), TokenRole::Number});
    d.delimited.append({re(QStringLiteral("#[^\\n]*")), {}, TokenRole::Comment});
    d.delimited.append({re(QStringLiteral("[rRbBfFuU]{0,2}\"\"\"")), re(QStringLiteral("\"\"\"")), TokenRole::String});
    d.delimited.append({re(QStringLiteral("[rRbBfFuU]{0,2}'''")), re(QStringLiteral("'''")), TokenRole::String});
    d.delimited.append({re(QStringLiteral("[rRbBfFuU]{0,2}") + dqString), {}, TokenRole::String});
    d.delimited.append({re(QStringLiteral("[rRbBfFuU]{0,2}") + sqString), {}, TokenRole::String});
    return d;
}

LanguageDefinition javascript(bool ts)
{
    LanguageDefinition d;
    d.name = ts ? QStringLiteral("TypeScript") : QStringLiteral("JavaScript");
    d.lineComment = QStringLiteral("//");
    QStringList kw = {"async", "await", "break", "case", "catch", "class", "const", "continue", "debugger",
                      "default", "delete", "do", "else", "export", "extends", "finally", "for", "function", "if",
                      "import", "in", "instanceof", "let", "new", "of", "return", "static", "super", "switch",
                      "this", "throw", "try", "typeof", "var", "void", "while", "with", "yield", "true", "false",
                      "null", "undefined", "get", "set", "from", "as"};
    QStringList types = {"Array", "Object", "String", "Number", "Boolean", "Promise", "Map", "Set", "Date", "JSON",
                         "Math", "console", "window", "document", "Error", "RegExp", "Symbol"};
    if (ts) {
        kw += {"interface", "type", "enum", "implements", "namespace", "declare", "abstract", "readonly", "private",
               "protected", "public", "keyof", "infer", "is", "satisfies"};
        types += {"string", "number", "boolean", "any", "unknown", "never", "object", "bigint", "symbol"};
    }
    d.rules.append({re(words(types)), TokenRole::Type});
    d.rules.append({re(words(kw)), TokenRole::Keyword});
    d.rules.append({re(QStringLiteral("\\b[A-Za-z_$][\\w$]*(?=\\s*\\()")), TokenRole::Function});
    d.rules.append({re(numberPattern), TokenRole::Number});
    d.delimited.append({re(QStringLiteral("//[^\\n]*")), {}, TokenRole::Comment});
    d.delimited.append({re(QStringLiteral("/\\*")), re(QStringLiteral("\\*/")), TokenRole::Comment});
    d.delimited.append({re(QStringLiteral("`")), re(QStringLiteral("(?<!\\\\)`")), TokenRole::String});
    // JSX attribute values (`className="a b` ... `c"`) can run over several lines. Listed before the plain strings so
    // they win the tie at the same start.
    d.delimited.append({re(QStringLiteral("(?<==)\"")), re(QStringLiteral("\"")), TokenRole::String});
    d.delimited.append({re(QStringLiteral("(?<==)'")), re(QStringLiteral("'")), TokenRole::String});
    d.delimited.append({re(dqString), {}, TokenRole::String});
    d.delimited.append({re(sqString), {}, TokenRole::String});
    return d;
}

LanguageDefinition java()
{
    LanguageDefinition d;
    d.name = QStringLiteral("Java");
    d.lineComment = QStringLiteral("//");
    d.rules.append({re(QStringLiteral("\\b[A-Z][A-Za-z0-9_]*\\b")), TokenRole::Type});
    d.rules.append({re(words({"boolean", "byte", "char", "short", "int", "long", "float", "double", "void", "var",
                              "String", "Object", "Integer", "Long", "Double", "Boolean", "List", "Map", "Set"})),
                    TokenRole::Type});
    d.rules.append({re(QStringLiteral("\\b[A-Za-z_$][\\w$]*(?=\\s*\\()")), TokenRole::Function});
    d.rules.append({re(words({"abstract", "assert", "break", "case", "catch", "class", "const", "continue",
                              "default", "do", "else", "enum", "extends", "final", "finally", "for", "goto", "if",
                              "implements", "import", "instanceof", "interface", "native", "new", "package",
                              "private", "protected", "public", "return", "static", "strictfp", "super", "switch",
                              "synchronized", "this", "throw", "throws", "transient", "try", "volatile", "while",
                              "true", "false", "null", "record", "sealed", "permits", "yield", "non-sealed"})),
                    TokenRole::Keyword});
    d.rules.append({re(QStringLiteral("@[A-Za-z_]\\w*(?:\\.[A-Za-z_]\\w*)*")), TokenRole::Attribute});
    d.rules.append({re(QStringLiteral("\\b(?:0[xX][0-9a-fA-F_]+|0[bB][01_]+|\\d[\\d_]*(?:\\.\\d[\\d_]*)?(?:[eE][+-]?\\d+)?)[lLfFdD]?\\b")),
                    TokenRole::Number});
    d.delimited.append({re(QStringLiteral("//[^\\n]*")), {}, TokenRole::Comment});
    d.delimited.append({re(QStringLiteral("/\\*")), re(QStringLiteral("\\*/")), TokenRole::Comment});
    d.delimited.append({re(QStringLiteral("\"\"\"")), re(QStringLiteral("\"\"\"")), TokenRole::String}); // text block
    d.delimited.append({re(dqString), {}, TokenRole::String});
    d.delimited.append({re(sqString), {}, TokenRole::String});
    return d;
}

LanguageDefinition kotlin()
{
    LanguageDefinition d;
    d.name = QStringLiteral("Kotlin");
    d.lineComment = QStringLiteral("//");
    d.rules.append({re(QStringLiteral("\\b[A-Z][A-Za-z0-9_]*\\b")), TokenRole::Type});
    d.rules.append({re(words({"Int", "Long", "Short", "Byte", "Float", "Double", "Boolean", "Char", "String", "Unit",
                              "Any", "Nothing", "Array", "List", "MutableList", "Map", "MutableMap", "Set",
                              "MutableSet", "Pair", "Triple"})),
                    TokenRole::Type});
    d.rules.append({re(QStringLiteral("\\b[A-Za-z_]\\w*(?=\\s*\\()")), TokenRole::Function});
    d.rules.append({re(QStringLiteral("\\bfun\\s+(?:<[^>]*>\\s*)?(?:[\\w.<>?]+\\.)?(\\w+)"), RE::NoPatternOption),
                    TokenRole::Function, 1});
    d.rules.append({re(words({"as", "break", "class", "continue", "do", "else", "false", "for", "fun", "if", "in",
                              "interface", "is", "null", "object", "package", "return", "super", "this", "throw",
                              "true", "try", "typealias", "typeof", "val", "var", "when", "while", "by", "catch",
                              "constructor", "delegate", "dynamic", "field", "file", "finally", "get", "import",
                              "init", "param", "property", "receiver", "set", "setparam", "value", "where",
                              "abstract", "actual", "annotation", "companion", "const", "crossinline", "data",
                              "enum", "expect", "external", "final", "infix", "inline", "inner", "internal",
                              "lateinit", "noinline", "open", "operator", "out", "override", "private",
                              "protected", "public", "reified", "sealed", "suspend", "tailrec", "vararg"})),
                    TokenRole::Keyword});
    d.rules.append({re(QStringLiteral("@[A-Za-z_]\\w*(?::[A-Za-z_]\\w*)?")), TokenRole::Attribute});
    d.rules.append({re(QStringLiteral("\\b(?:0[xX][0-9a-fA-F_]+|0[bB][01_]+|\\d[\\d_]*(?:\\.\\d[\\d_]*)?(?:[eE][+-]?\\d+)?)[uUlLfF]*\\b")),
                    TokenRole::Number});
    d.delimited.append({re(QStringLiteral("//[^\\n]*")), {}, TokenRole::Comment});
    d.delimited.append({re(QStringLiteral("/\\*")), re(QStringLiteral("\\*/")), TokenRole::Comment});
    d.delimited.append({re(QStringLiteral("\"\"\"")), re(QStringLiteral("\"\"\"")), TokenRole::String}); // raw string
    d.delimited.append({re(dqString), {}, TokenRole::String});
    d.delimited.append({re(sqString), {}, TokenRole::String});
    return d;
}

LanguageDefinition json()
{
    LanguageDefinition d;
    d.name = QStringLiteral("JSON");
    d.rules.append({re(QStringLiteral("\\b(?:true|false|null)\\b")), TokenRole::Keyword});
    d.rules.append({re(QStringLiteral("-?\\b\\d+(?:\\.\\d+)?(?:[eE][+-]?\\d+)?\\b")), TokenRole::Number});
    // Keys are listed before plain strings so they win ties at the same start position.
    d.delimited.append({re(QStringLiteral("\"(?:[^\"\\\\]|\\\\.)*\"(?=\\s*:)")), {}, TokenRole::Attribute});
    d.delimited.append({re(dqString), {}, TokenRole::String});
    return d;
}

// .http / .rest request files (VS Code REST Client, IntelliJ HTTP client).
LanguageDefinition http()
{
    LanguageDefinition d;
    d.name = QStringLiteral("HTTP");
    d.lineComment = QStringLiteral("#");
    d.rules.append({re(QStringLiteral("\\b(?:true|false|null)\\b")), TokenRole::Keyword});
    d.rules.append({re(QStringLiteral("-?\\b\\d+(?:\\.\\d+)?\\b")), TokenRole::Number});
    d.rules.append({re(QStringLiteral("^[A-Za-z][\\w-]*(?=:\\s)")), TokenRole::Attribute});              // Header-Name: value
    d.rules.append({re(QStringLiteral("\\bhttps?://[^\\s{}]+")), TokenRole::Link});
    d.rules.append({re(QStringLiteral("^(?:GET|POST|PUT|PATCH|DELETE|HEAD|OPTIONS|TRACE|CONNECT)(?=\\s)")), TokenRole::Keyword});
    d.rules.append({re(QStringLiteral("\\sHTTP/[\\d.]+\\s*$")), TokenRole::Keyword});
    d.rules.append({re(QStringLiteral("^@[\\w.$-]+(?=\\s*=)")), TokenRole::Type});                      // @host = …
    d.rules.append({re(QStringLiteral("^<@?\\s+\\S.*$")), TokenRole::Preprocessor});                  // < ./body.json
    d.rules.append({re(QStringLiteral("^>>!?\\s.*$")), TokenRole::Preprocessor});                     // >> out.json
    d.rules.append({re(QStringLiteral("^\\s*(?:#|//)\\s*@[\\w-]+.*$")), TokenRole::Preprocessor});    // # @name login
    d.rules.append({re(QStringLiteral("\\{\\{[^}]*\\}\\}")), TokenRole::Function});
    d.rules.append({re(QStringLiteral("^###.*$")), TokenRole::Heading});
    d.delimited.append({re(QStringLiteral("^\\s*(?:#(?!##)|//)(?!\\s*@[\\w-]).*$")), {}, TokenRole::Comment});
    d.delimited.append({re(QStringLiteral("\"(?:[^\"\\\\]|\\\\.)*\"(?=\\s*:)")), {}, TokenRole::Attribute, true}); // JSON keys
    d.delimited.append({re(dqString), {}, TokenRole::String, true});
    d.interpolation = re(QStringLiteral("\\{\\{[^}]*\\}\\}"));
    d.interpolationRole = TokenRole::Function;
    return d;
}

LanguageDefinition markup(const QString &name, bool html)
{
    LanguageDefinition d;
    d.name = name;
    d.rules.append({re(QStringLiteral("</?[A-Za-z][\\w:.-]*|/?>|<\\?[\\w-]*|\\?>")), TokenRole::Tag});
    d.rules.append({re(QStringLiteral("&[#\\w]+;")), TokenRole::Number});
    d.rules.append({re(QStringLiteral("\\b[A-Za-z_:][\\w:.-]*(?=\\s*=)")), TokenRole::Attribute});
    if (html)
        d.rules.append({re(QStringLiteral("<!DOCTYPE[^>]*>"), RE::CaseInsensitiveOption), TokenRole::Preprocessor});
    d.delimited.append({re(QStringLiteral("<!--")), re(QStringLiteral("-->")), TokenRole::Comment});
    // Strings only make sense inside tags; approximated by matching quoted values after '='.
    // Attribute values may run over several lines (long class lists).
    d.delimited.append({re(QStringLiteral("(?<==)\\s*\"")), re(QStringLiteral("\"")), TokenRole::String});
    d.delimited.append({re(QStringLiteral("(?<==)\\s*'")), re(QStringLiteral("'")), TokenRole::String});
    return d;
}

LanguageDefinition css()
{
    LanguageDefinition d;
    d.name = QStringLiteral("CSS");
    d.rules.append({re(QStringLiteral("[.#][A-Za-z_-][\\w-]*")), TokenRole::Type});
    d.rules.append({re(QStringLiteral("[A-Za-z-]+(?=\\s*:)")), TokenRole::Attribute});
    d.rules.append({re(QStringLiteral("@[A-Za-z-]+")), TokenRole::Keyword});
    d.rules.append({re(QStringLiteral("!important")), TokenRole::Keyword});
    d.rules.append({re(QStringLiteral("#[0-9a-fA-F]{3,8}\\b")), TokenRole::Number});
    d.rules.append({re(QStringLiteral("-?\\b\\d+(?:\\.\\d+)?(?:px|em|rem|%|vh|vw|s|ms|deg|pt|fr)?\\b")), TokenRole::Number});
    d.rules.append({re(QStringLiteral("\\b[A-Za-z-]+(?=\\()")), TokenRole::Function});
    d.delimited.append({re(QStringLiteral("/\\*")), re(QStringLiteral("\\*/")), TokenRole::Comment});
    d.delimited.append({re(dqString), {}, TokenRole::String});
    d.delimited.append({re(sqString), {}, TokenRole::String});
    return d;
}

LanguageDefinition markdown()
{
    // Rules apply in order and later ones win, so block-level markers come last and inline spans first.
    LanguageDefinition d;
    d.name = QStringLiteral("Markdown");
    auto add = [&d](const char *pattern, TokenRole role, int group = 0) {
        d.rules.append({re(QString::fromLatin1(pattern)), role, group});
    };
    add("\\\\[\\\\`*_{}\\[\\]<>()#+\\-.!|~]", TokenRole::Number);                       // escapes: \*  \#
    add("<[A-Za-z/][^>\\n]*>", TokenRole::Tag);                                          // inline HTML
    add("<!--.*?-->", TokenRole::Comment);
    add("<(?:https?|ftp|mailto):[^>\\s]+>|<[^@\\s<>]+@[^@\\s<>]+\\.[^@\\s<>]+>", TokenRole::Link); // <autolinks>
    add("\\bhttps?://[^\\s<>)\\]]+", TokenRole::Link);                                   // bare URLs
    add("~~[^~\\n]+~~", TokenRole::Comment);                                             // strikethrough
    add("(?<![\\w*])\\*[^*\\s](?:[^*\\n]*[^*\\s])?\\*(?!\\*)|(?<![\\w_])_[^_\\s](?:[^_\\n]*[^_\\s])?_(?![\\w_])", TokenRole::Emphasis);
    add("\\*\\*[^*\\s](?:[^\\n]*?[^*\\s])?\\*\\*|(?<!\\w)__[^_\\s](?:[^\\n]*?[^_\\s])?__(?!\\w)", TokenRole::Strong);
    add("(?<!\\w)\\*{3}[^*\\n]+\\*{3}|(?<!\\w)_{3}[^_\\n]+_{3}(?!\\w)", TokenRole::Strong);
    add("!?\\[[^\\]\\n]*\\]\\([^)\\n]*\\)", TokenRole::Link);                            // [text](url)  ![alt](src)
    add("!?\\[[^\\]\\n]*\\]\\s?\\[[^\\]\\n]*\\]", TokenRole::Link);                      // [text][ref]
    add("\\[[ xX]\\](?=\\s)", TokenRole::Number);                                        // task box
    add("``[^\\n]+?``|`[^`\\n]+`", TokenRole::Code);                                     // `code`  ``a `b` c``
    add("^\\s{0,3}\\[[^\\]\\n]+\\]:\\s.*", TokenRole::Link);                             // [ref]: url "title"
    add("^\\s*\\|?(?:\\s*:?-{2,}:?\\s*\\|)+\\s*(?::?-{2,}:?)?\\s*$", TokenRole::Comment); // | --- | :---: |
    add("(?<=\\s|^)\\|(?=\\s|$)", TokenRole::Comment);                                   // table pipes
    add("^\\s*(?:[-*+]|\\d+[.)])\\s", TokenRole::Keyword);                               // list markers
    add("^\\s*>[> ]*", TokenRole::Keyword);                                              // quote markers
    add("^\\s{0,3}>.*", TokenRole::Comment);                                             // quoted text
    add("^\\s{0,3}=+\\s*$|^\\s{0,3}-{2,}\\s*$", TokenRole::Heading);                     // setext underline
    add("^\\s{0,3}(?:[-*_][ \\t]*){3,}$", TokenRole::Comment);                           // --- *** ___
    add("^\\s{0,3}#{1,6}(?:\\s.*|$)", TokenRole::Heading);                               // # Heading
    // Fenced code: ``` or ~~~, closed by the same character (at least as long as the opening).
    d.delimited.append({re(QStringLiteral("^\\s*```[^\\n]*")), re(QStringLiteral("^\\s*```+\\s*$")), TokenRole::Code});
    d.delimited.append({re(QStringLiteral("^\\s*~~~[^\\n]*")), re(QStringLiteral("^\\s*~~~+\\s*$")), TokenRole::Code});
    d.delimited.append({re(QStringLiteral("<!--")), re(QStringLiteral("-->")), TokenRole::Comment});
    return d;
}

LanguageDefinition csv(bool tabs)
{
    // No rules: SyntaxHighlighter::highlightCsv tracks fields, quotes and columns itself.
    LanguageDefinition d;
    d.name = tabs ? QStringLiteral("TSV") : QStringLiteral("CSV");
    d.csv = true;
    if (tabs)
        d.csvDelimiter = QLatin1Char('\t');
    return d;
}

LanguageDefinition rust()
{
    LanguageDefinition d;
    d.name = QStringLiteral("Rust"); // CodeEditorTyping tests this name (no auto-closed ' after a lifetime)
    d.lineComment = QStringLiteral("//");
    // Types: the primitives, the prelude's and CamelCase names (Rust's convention); a lone capital is a generic.
    d.rules.append({re(words({"i8", "i16", "i32", "i64", "i128", "isize", "u8", "u16", "u32", "u64", "u128", "usize", "f32",
                              "f64", "bool", "char", "str", "String", "Vec", "Option", "Result", "Box", "Rc", "Arc",
                              "Some", "None", "Ok", "Err"})),
                    TokenRole::Type});
    d.rules.append({re(QStringLiteral("\\b[A-Z][A-Za-z0-9]*[a-z][A-Za-z0-9]*\\b|\\b[A-Z]\\b")), TokenRole::Type});
    d.rules.append({re(QStringLiteral("\\b[a-z_]\\w*(?=\\s*(?:::\\s*<[^>\\n]*>\\s*)?\\()")), TokenRole::Function});
    d.rules.append({re(QStringLiteral("\\bfn\\s+([A-Za-z_]\\w*)")), TokenRole::Function, 1});
    d.rules.append({re(words({"as", "async", "await", "break", "const", "continue", "crate", "dyn", "else", "enum", "extern",
                              "false", "fn", "for", "if", "impl", "in", "let", "loop", "match", "mod", "move", "mut",
                              "pub", "ref", "return", "self", "Self", "static", "struct", "super", "trait", "true",
                              "type", "unsafe", "use", "where", "while", "yield", "macro_rules", "union"})),
                    TokenRole::Keyword});
    // println!, vec![…], my_macro! { … }.
    d.rules.append({re(QStringLiteral("\\b[A-Za-z_]\\w*!(?=\\s*[(\\[{])")), TokenRole::Preprocessor});
    // 'a, 'static: a quote and a name not closed by another quote (that is a char literal, below).
    d.rules.append({re(QStringLiteral("'[A-Za-z_]\\w*\\b(?!')")), TokenRole::Tag});
    d.rules.append({re(QStringLiteral("\\b(?:0x[0-9a-fA-F_]+|0o[0-7_]+|0b[01_]+|\\d[\\d_]*(?:\\.\\d[\\d_]*)?(?:[eE][+-]?\\d[\\d_]*)?)"
                                      "(?:[iu](?:8|16|32|64|128|size)|f32|f64)?\\b")),
                    TokenRole::Number});
    // #[derive(Debug)], #![allow(…)]: strings inside keep their own colour (delimited rules win).
    d.rules.append({re(QStringLiteral("#!?\\[[^\\]\\n]*\\]?")), TokenRole::Preprocessor});
    d.delimited.append({re(QStringLiteral("//[^\\n]*")), {}, TokenRole::Comment}); // also /// and //! doc comments
    d.delimited.append({re(QStringLiteral("/\\*")), re(QStringLiteral("\\*/")), TokenRole::Comment, false, true}); // they nest
    // Raw strings: r"…", r#"…"#, r##"…"## (b / c prefixes too); they may span lines.
    d.delimited.append({re(QStringLiteral("\\b[bc]?r##\"")), re(QStringLiteral("\"##")), TokenRole::String});
    d.delimited.append({re(QStringLiteral("\\b[bc]?r#\"")), re(QStringLiteral("\"#")), TokenRole::String});
    d.delimited.append({re(QStringLiteral("\\b[bc]?r\"")), re(QStringLiteral("\"")), TokenRole::String});
    // Ordinary strings may span lines too. \G pins the end search to where it starts, skipping \".
    d.delimited.append({re(QStringLiteral("(?<!\\w)[bc]?\"")), re(QStringLiteral("\\G(?:[^\"\\\\]|\\\\.)*\"")), TokenRole::String});
    // Char literals: 'a', '\n', '\u{1F600}', b'x'.
    d.delimited.append({re(QStringLiteral("(?<!\\w)b?'(?:[^'\\\\\\n]|\\\\(?:x[0-9a-fA-F]{2}|u\\{[0-9a-fA-F_]{1,6}\\}|.))'")), {},
                        TokenRole::String});
    return d;
}

// TOML (Cargo.toml, pyproject.toml, rustfmt.toml …).
LanguageDefinition toml()
{
    LanguageDefinition d;
    d.name = QStringLiteral("TOML");
    d.lineComment = QStringLiteral("#");
    d.rules.append({re(QStringLiteral("\\b(?:true|false|inf|nan)\\b")), TokenRole::Keyword});
    // Numbers, also dates and times (1979-05-27T07:32:00Z).
    d.rules.append({re(QStringLiteral("(?<![\\w.-])[+-]?(?:0x[0-9a-fA-F_]+|0o[0-7_]+|0b[01_]+|\\d[\\d_]*(?:\\.\\d[\\d_]*)?(?:[eE][+-]?\\d+)?)"
                                      "(?:[-T :.Z+]\\d[\\dT:.Z+-]*)?(?![\\w.-])")),
                    TokenRole::Number});
    // Keys before `=` (dotted ones too, also in inline tables); [table] and [[array of tables]] headers.
    d.rules.append({re(QStringLiteral("^\\s*([A-Za-z0-9_-]+(?:\\s*\\.\\s*[A-Za-z0-9_-]+)*)\\s*=")), TokenRole::Attribute, 1});
    d.rules.append({re(QStringLiteral("(?<=[{,])\\s*([A-Za-z0-9_.-]+)\\s*=")), TokenRole::Attribute, 1});
    d.rules.append({re(QStringLiteral("^\\s*\\[\\[?[^\\]\\n]*\\]\\]?")), TokenRole::Tag});
    d.delimited.append({re(QStringLiteral("#[^\\n]*")), {}, TokenRole::Comment});
    d.delimited.append({re(QStringLiteral("\"\"\"")), re(QStringLiteral("\"\"\"")), TokenRole::String});
    d.delimited.append({re(QStringLiteral("'''")), re(QStringLiteral("'''")), TokenRole::String});
    // Quoted keys ("a.b" = …) before the strings, so they win ties at the same start (as JSON keys do).
    d.delimited.append({re(QStringLiteral("\"(?:[^\"\\\\\\n]|\\\\.)*\"(?=\\s*[.=])|'[^'\\n]*'(?=\\s*[.=])")), {}, TokenRole::Attribute});
    d.delimited.append({re(dqString), {}, TokenRole::String});
    d.delimited.append({re(QStringLiteral("'[^'\\n]*'")), {}, TokenRole::String});
    return d;
}

// Words of a shell command line: `-`, `.` and `/` join words there (`--if-needed`, `./test`), so \b would split them.
QString shellWords(const QStringList &w)
{
    return QStringLiteral("(?<![\\w./-])(?:") + w.join(QLatin1Char('|')) + QStringLiteral(")(?![\\w./-])");
}

LanguageDefinition shell()
{
    LanguageDefinition d;
    d.name = QStringLiteral("Shell");
    d.lineComment = QStringLiteral("#");
    // $name, ${…}, $1, $@ …, and the opening of $( … ) / $(( … )).
    const QString expansion = QStringLiteral("(?<!\\\\)\\$(?:\\{[^}\\n]*\\}|[A-Za-z_]\\w*|[0-9@#?$!*-]|\\(\\(?)");
    d.rules.append({re(shellWords({"echo", "printf", "cd", "pwd", "pushd", "popd", "dirs", "ls", "cat", "grep", "egrep",
                                   "sed", "awk", "find", "xargs", "sort", "uniq", "head", "tail", "wc", "cut", "tr", "tee",
                                   "mkdir", "rmdir", "rm", "cp", "mv", "ln", "touch", "chmod", "chown", "basename",
                                   "dirname", "realpath", "readlink", "mktemp", "sleep", "date", "env", "which", "curl",
                                   "wget", "tar", "sudo", "kill", "wait", "test", "read", "readarray", "mapfile", "eval",
                                   "exec", "set", "shopt", "alias", "unalias", "getopts", "command", "builtin", "type",
                                   "hash", "let", "ulimit", "umask", "jobs", "fg", "bg", "disown", "true", "false"})),
                    TokenRole::Function});
    d.rules.append({re(shellWords({"if", "then", "else", "elif", "fi", "for", "while", "until", "do", "done", "case",
                                   "esac", "in", "function", "select", "time", "coproc", "return", "exit", "break",
                                   "continue", "local", "export", "readonly", "declare", "typeset", "unset", "shift",
                                   "source", "trap"})),
                    TokenRole::Keyword});
    // `name() {` and `function name`.
    d.rules.append({re(QStringLiteral("^\\s*(?:function\\s+)?([A-Za-z_][\\w:.-]*)\\s*\\(\\s*\\)")), TokenRole::Function, 1});
    d.rules.append({re(QStringLiteral("\\bfunction\\s+([A-Za-z_][\\w:.-]*)")), TokenRole::Function, 1});
    // The name in an assignment (NAME=…, arr[i]=…, x+=…), coloured like the $NAME that reads it.
    d.rules.append({re(QStringLiteral("(?<![\\w$./-])([A-Za-z_]\\w*)(?=(?:\\[[^\\]\\n]*\\])?\\+?=)")), TokenRole::Type, 1});
    // Tests: [ ], [[ ]], the comparison operators and the file / string tests after an opening bracket.
    d.rules.append({re(QStringLiteral("\\[\\[|\\]\\]|(?<![\\w\\]$])\\[(?=\\s)|(?<=\\s)\\](?![\\w\\[])")), TokenRole::Keyword});
    d.rules.append({re(QStringLiteral("(?<=\\s)-(?:eq|ne|lt|le|gt|ge|nt|ot|ef)(?=\\s)")), TokenRole::Keyword});
    d.rules.append({re(QStringLiteral("(?:\\[\\[?|!|&&|\\|\\|)\\s+(-[a-zA-Z])(?=\\s)")), TokenRole::Keyword, 1});
    d.rules.append({re(QStringLiteral("(?<![\\w.$/-])\\d+(?:\\.\\d+)?(?![\\w./-])")), TokenRole::Number});
    d.rules.append({re(expansion), TokenRole::Type});
    d.rules.append({re(QStringLiteral("^#!.*")), TokenRole::Preprocessor});
    // A comment starts a word: `${#arr[@]}` and `a#b` are not comments. The first-line #! stays the shebang.
    d.delimited.append({re(QStringLiteral("(?:^(?!#!)|(?<=[\\s;&|(]))#[^\\n]*")), {}, TokenRole::Comment});
    // Both quote kinds can span lines in a shell script. \G pins the end search to where it starts, skipping \".
    d.delimited.append({re(QStringLiteral("\\$'")), re(QStringLiteral("\\G(?:[^'\\\\]|\\\\.)*'")), TokenRole::String});
    d.delimited.append({re(QStringLiteral("(?<!\\\\)\"")), re(QStringLiteral("\\G(?:[^\"\\\\]|\\\\.)*\"")), TokenRole::String, true});
    d.delimited.append({re(QStringLiteral("(?<!\\\\)'")), re(QStringLiteral("'")), TokenRole::String});
    d.interpolation = re(expansion);
    d.heredocs = true;
    return d;
}

struct Registry {
    QHash<QString, LanguageDefinition> defs; // keyed by language name
    QHash<QString, QString> byExtension;     // lowercase extension -> language name
    QHash<QString, QString> byFileName;      // exact lowercase file name -> language name

    Registry()
    {
        auto add = [this](const LanguageDefinition &d, const QStringList &exts, const QStringList &names = {}) {
            defs.insert(d.name, d);
            for (const QString &e : exts)
                byExtension.insert(e, d.name);
            for (const QString &n : names)
                byFileName.insert(n, d.name);
        };
        add(cFamily(QStringLiteral("C"), false), {"c"});
        add(cFamily(QStringLiteral("C++"), true), {"cpp", "cc", "cxx", "c++", "h", "hh", "hpp", "hxx", "h++", "ipp", "tpp", "inl", "ino", "qml"});
        add(python(), {"py", "pyw", "pyi"});
        add(javascript(false), {"js", "mjs", "cjs", "jsx"});
        add(javascript(true), {"ts", "tsx", "mts", "cts"});
        add(java(), {"java"});
        add(kotlin(), {"kt", "kts"});
        add(json(), {"json", "jsonc", "webmanifest"}, {".eslintrc", ".prettierrc"});
        add(markup(QStringLiteral("HTML"), true), {"html", "htm", "xhtml"});
        add(markup(QStringLiteral("XML"), false), {"xml", "xsl", "xslt", "svg", "ui", "qrc", "ts_xml", "plist", "rss", "atom", "xsd", "pom"});
        add(css(), {"css"});
        add(http(), {"http", "rest"});
        add(markdown(), {"md", "markdown", "mdown"});
        add(csv(false), {"csv"});
        add(csv(true), {"tsv"});
        add(rust(), {"rs"});
        add(toml(), {"toml"}, {"cargo.lock", "pipfile", "poetry.lock", "uv.lock"});
        add(shell(), {"sh", "bash", "zsh", "ksh", "env", "profile", "bashrc", "zshrc"},
            {".bashrc", ".zshrc", ".profile", ".bash_profile", ".bash_aliases"});
    }
};

const Registry &registry()
{
    static const Registry r;
    return r;
}

} // namespace

namespace Languages {

const LanguageDefinition *forFile(const QString &fileName, const QString &firstLine)
{
    const Registry &r = registry();
    const QString base = QFileInfo(fileName).fileName().toLower();
    QString lang = r.byFileName.value(base);
    if (lang.isEmpty())
        lang = r.byExtension.value(QFileInfo(base).suffix());
    if (lang.isEmpty() && firstLine.startsWith(QLatin1String("#!"))) {
        // #!/bin/bash, #!/usr/bin/env -S python3 -u …: the interpreter is the first word after the path (and env).
        static const QRegularExpression interp(QStringLiteral("^#!\\s*\\S*/(?:env\\s+(?:-\\S+\\s+)*)?([A-Za-z]+)"));
        static const QHash<QString, QString> byInterpreter{
            {QStringLiteral("sh"), QStringLiteral("Shell")},          {QStringLiteral("bash"), QStringLiteral("Shell")},
            {QStringLiteral("zsh"), QStringLiteral("Shell")},         {QStringLiteral("ksh"), QStringLiteral("Shell")},
            {QStringLiteral("dash"), QStringLiteral("Shell")},        {QStringLiteral("ash"), QStringLiteral("Shell")},
            {QStringLiteral("python"), QStringLiteral("Python")},     {QStringLiteral("node"), QStringLiteral("JavaScript")},
            {QStringLiteral("deno"), QStringLiteral("TypeScript")},   {QStringLiteral("bun"), QStringLiteral("TypeScript")}};
        lang = byInterpreter.value(interp.match(firstLine).captured(1));
    }
    if (lang.isEmpty())
        return nullptr;
    auto it = r.defs.constFind(lang);
    return it == r.defs.constEnd() ? nullptr : &it.value();
}

QString nameForFile(const QString &fileName)
{
    const LanguageDefinition *d = forFile(fileName);
    return d ? d->name : QStringLiteral("Plain Text");
}

} // namespace Languages
