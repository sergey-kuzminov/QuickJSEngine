//
// Copyright Kuzminov Sergey (kuzminov_sergey@mail.ru) 2026
//
// Distributed under the Unlicense License. (See accompanying
// file UNLICENSE.txt or copy at https://unlicense.org/)
//

#include "JsErrorTranslator.h"

#include <QList>
#include <QRegularExpression>

// Host-side translation of engine error messages into Russian. The engine
// itself never translates: uncaughtException and the error values keep the
// engine's own message text (QJSEngine parity), and the host decides what
// to show the end user by passing a reported message through this function.
//
// The tables are pinned to the vendored quickjs-ng 0.19.0 message formats
// (quickjs.c / libregexp.c) plus this wrapper's own module-loading texts;
// re-verify them whenever the vendored engine is upgraded. quickjs-ng
// emits most runtime messages lower-case and the parser messages
// capitalized - matching is case-insensitive to cover both spellings.
//
// An "ErrorClass: " prefix (the shape Error.prototype.toString produces)
// is split off and kept untranslated; the class name is an identifier.
// The body must match a rule IN FULL: exact rules compare the whole body,
// parametrized rules are anchored (^...$). The previous substring-replace
// approach corrupted longer messages that merely contained a known
// fragment ("invalid regular expression" biting "invalid regular
// expression flags", "duplicate parameter name" biting quickjs-ng's
// "Duplicate parameter name not allowed in this context"). Unrecognized
// messages pass through unchanged. The r16 expansion follows the
// reachable-format selection for this wrapper: engine texts that no
// wrapper entry point can trigger (serialization, bytecode verifier,
// unused C-API) are deliberately absent from the table.

QString translateJsError(const QString& errorMessage) {
    if (errorMessage.isEmpty())
        return errorMessage;

    // Split "ErrorClass: body" (Error.prototype.toString shape); anything
    // without such a prefix is matched as a whole.
    QString prefix;
    QString body = errorMessage;
    static const QRegularExpression classSplit(QStringLiteral("^(\\w*Error): (.+)$"));
    const QRegularExpressionMatch split = classSplit.match(errorMessage);
    if (split.hasMatch()) {
        prefix = split.captured(1) + QLatin1String(": ");
        body = split.captured(2);
    }

    // Parameterless formats: one case-insensitive whole-body compare.
    struct ExactRule { QString en; QString ru; };
    static const QList<ExactRule> exact = {
        // -- parser: quickjs.c js_parse_error literals --
        {QStringLiteral("invalid number literal"), QStringLiteral("неверный числовой литерал")},
        {QStringLiteral("Invalid or unexpected token"), QStringLiteral("недопустимый или неожиданный токен")},
        {QStringLiteral("Unexpected number"), QStringLiteral("неожиданное число")},
        {QStringLiteral("Unexpected string"), QStringLiteral("неожиданная строка")},
        {QStringLiteral("Unexpected regexp"), QStringLiteral("неожиданное регулярное выражение")},
        {QStringLiteral("Unexpected string template"), QStringLiteral("неожиданный шаблон строки")},
        {QStringLiteral("unexpected end of input"), QStringLiteral("неожиданный конец ввода")},
        {QStringLiteral("unexpected end of string"), QStringLiteral("неожиданный конец строки")},
        {QStringLiteral("unexpected end of comment"), QStringLiteral("неожиданный конец комментария")},
        {QStringLiteral("unexpected end of regexp"), QStringLiteral("неожиданный конец регулярного выражения")},
        {QStringLiteral("unexpected character"), QStringLiteral("неожиданный символ")},
        {QStringLiteral("unexpected data at the end"), QStringLiteral("неожиданные данные в конце")},
        {QStringLiteral("invalid UTF-8 sequence"), QStringLiteral("недопустимая последовательность UTF-8")},
        {QStringLiteral("Octal literals are not allowed in strict mode"), QStringLiteral("восьмеричные литералы не разрешены в строгом режиме")},
        {QStringLiteral("Duplicate parameter name not allowed in this context"), QStringLiteral("дублирующееся имя параметра не разрешено в этом контексте")},
        {QStringLiteral("duplicate __proto__ property name"), QStringLiteral("дублирующееся имя свойства __proto__")},
        {QStringLiteral("duplicate default"), QStringLiteral("дублирующийся default")},
        {QStringLiteral("duplicate label name"), QStringLiteral("дублирующееся имя метки")},
        {QStringLiteral("invalid redefinition of a variable"), QStringLiteral("недопустимое переопределение переменной")},
        {QStringLiteral("invalid redefinition of global identifier"), QStringLiteral("недопустимое переопределение глобального идентификатора")},
        {QStringLiteral("invalid redefinition of global identifier in module code"), QStringLiteral("недопустимое переопределение глобального идентификатора в коде модуля")},
        {QStringLiteral("invalid redefinition of lexical identifier"), QStringLiteral("недопустимое переопределение лексического идентификатора")},
        {QStringLiteral("invalid redefinition of parameter name"), QStringLiteral("недопустимое переопределение имени параметра")},
        {QStringLiteral("break must be inside a loop or switch"), QStringLiteral("break должен находиться внутри цикла или switch")},
        {QStringLiteral("continue must be inside a loop"), QStringLiteral("continue должен находиться внутри цикла")},
        {QStringLiteral("break/continue label not found"), QStringLiteral("метка break/continue не найдена")},
        {QStringLiteral("return not in a function"), QStringLiteral("return вне функции")},
        {QStringLiteral("return in a static initializer block"), QStringLiteral("return в статическом блоке инициализации")},
        {QStringLiteral("missing initializer for variable"), QStringLiteral("отсутствует инициализатор переменной")},
        {QStringLiteral("missing formal parameter"), QStringLiteral("отсутствует формальный параметр")},
        {QStringLiteral("variable name expected"), QStringLiteral("ожидается имя переменной")},
        {QStringLiteral("identifier expected"), QStringLiteral("ожидается идентификатор")},
        {QStringLiteral("identifier or string expected"), QStringLiteral("ожидается идентификатор или строка")},
        {QStringLiteral("string expected"), QStringLiteral("ожидается строка")},
        {QStringLiteral("function name expected"), QStringLiteral("ожидается имя функции")},
        {QStringLiteral("invalid destructuring target"), QStringLiteral("недопустимая цель деструктуризации")},
        {QStringLiteral("invalid assignment left-hand side"), QStringLiteral("недопустимая левая часть присваивания")},
        {QStringLiteral("invalid assignment syntax"), QStringLiteral("недопустимый синтаксис присваивания")},
        {QStringLiteral("invalid for-in/of left-hand side"), QStringLiteral("недопустимая левая часть в for in/of")},
        {QStringLiteral("invalid increment/decrement operand"), QStringLiteral("недопустимый операнд инкремента/декремента")},
        {QStringLiteral("invalid lvalue in strict mode"), QStringLiteral("недопустимое lvalue в строгом режиме")},
        {QStringLiteral("invalid property name"), QStringLiteral("недопустимое имя свойства")},
        {QStringLiteral("invalid method name"), QStringLiteral("недопустимое имя метода")},
        {QStringLiteral("invalid field name"), QStringLiteral("недопустимое имя поля")},
        {QStringLiteral("invalid switch statement"), QStringLiteral("недопустимый оператор switch")},
        {QStringLiteral("invalid keyword: with"), QStringLiteral("недопустимое ключевое слово: with")},
        {QStringLiteral("too complicated destructuring expression"), QStringLiteral("слишком сложное выражение деструктуризации")},
        {QStringLiteral("expecting catch or finally"), QStringLiteral("ожидается catch или finally")},
        {QStringLiteral("expecting 'as'"), QStringLiteral("ожидается 'as'")},
        {QStringLiteral("expecting field name"), QStringLiteral("ожидается имя поля")},
        {QStringLiteral("expecting target"), QStringLiteral("ожидается цель")},
        {QStringLiteral("from clause expected"), QStringLiteral("ожидается предложение from")},
        {QStringLiteral("expected 'of' or 'in' in for control expression"), QStringLiteral("ожидается 'of' или 'in' в управляющем выражении for")},
        {QStringLiteral("class statement requires a name"), QStringLiteral("объявлению класса требуется имя")},
        {QStringLiteral("class declarations can't appear in single-statement context"), QStringLiteral("объявление class не может стоять в контексте одиночного оператора")},
        {QStringLiteral("function declarations can't appear in single-statement context"), QStringLiteral("объявление function не может стоять в контексте одиночного оператора")},
        {QStringLiteral("lexical declarations can't appear in single-statement context"), QStringLiteral("лексические объявления не могут стоять в контексте одиночного оператора")},
        {QStringLiteral("unexpected 'await' keyword"), QStringLiteral("неожиданное ключевое слово 'await'")},
        {QStringLiteral("unexpected 'yield' keyword"), QStringLiteral("неожиданное ключевое слово 'yield'")},
        {QStringLiteral("await in default expression"), QStringLiteral("await в выражении по умолчанию")},
        {QStringLiteral("yield in default expression"), QStringLiteral("yield в выражении по умолчанию")},
        {QStringLiteral("cannot mix ?? with && or ||"), QStringLiteral("нельзя смешивать ?? с && или ||")},
        {QStringLiteral("cannot delete a direct reference in strict mode"), QStringLiteral("нельзя удалять прямую ссылку в строгом режиме")},
        {QStringLiteral("line terminator not allowed after throw"), QStringLiteral("перевод строки не разрешён после throw")},
        {QStringLiteral("Unexpected end of JSON input"), QStringLiteral("неожиданный конец JSON-ввода")},
        {QStringLiteral("assignment rest property must be last"), QStringLiteral("rest-свойство присваивания должно быть последним")},
        {QStringLiteral("rest element must be the last one"), QStringLiteral("rest-элемент должен быть последним")},
        {QStringLiteral("rest element cannot have a default value"), QStringLiteral("rest-элемент не может иметь значения по умолчанию")},
        {QStringLiteral("super() is only valid in a derived class constructor"), QStringLiteral("super() допустим только в конструкторе производного класса")},
        {QStringLiteral("'super' is only valid in a method"), QStringLiteral("'super' допустим только в методе")},
        {QStringLiteral("invalid use of 'super'"), QStringLiteral("недопустимое использование 'super'")},
        {QStringLiteral("private class field is already defined"), QStringLiteral("приватное поле класса уже определено")},
        {QStringLiteral("property constructor appears more than once"), QStringLiteral("свойство constructor встречается более одного раза")},
        {QStringLiteral("import.meta only valid in module code"), QStringLiteral("import.meta допустим только в коде модуля")},
        {QStringLiteral("new.target only allowed within functions"), QStringLiteral("new.target допустим только внутри функций")},
        {QStringLiteral("invalid use of 'import()'"), QStringLiteral("недопустимое использование 'import()'")},
        {QStringLiteral("'undefined' already declared"), QStringLiteral("'undefined' уже объявлен")},
        {QStringLiteral("'arguments' identifier is not allowed in class field initializer"), QStringLiteral("идентификатор 'arguments' не разрешён в инициализаторе поля класса")},
        {QStringLiteral("'yield' is a reserved identifier"), QStringLiteral("'yield' - зарезервированный идентификатор")},
        {QStringLiteral("'let' is not a valid lexical identifier"), QStringLiteral("'let' не является допустимым лексическим идентификатором")},

        // -- runtime: JS_Throw* literals --
        {QStringLiteral("not a function"), QStringLiteral("не является функцией")},
        {QStringLiteral("property is not a function"), QStringLiteral("свойство не является функцией")},
        {QStringLiteral("not a constructor"), QStringLiteral("не является конструктором")},
        {QStringLiteral("not an object"), QStringLiteral("не является объектом")},
        {QStringLiteral("not a generator"), QStringLiteral("не является генератором")},
        {QStringLiteral("cannot invoke a running generator"), QStringLiteral("нельзя вызвать работающий генератор")},
        {QStringLiteral("iterator must return an object"), QStringLiteral("итератор должен возвращать объект")},
        {QStringLiteral("must be called with new"), QStringLiteral("должен вызываться через new")},
        {QStringLiteral("class constructors must be invoked with 'new'"), QStringLiteral("конструкторы классов должны вызываться через 'new'")},
        {QStringLiteral("constructor requires 'new'"), QStringLiteral("конструктор требует 'new'")},
        {QStringLiteral("Cannot convert undefined or null to object"), QStringLiteral("Невозможно преобразовать undefined или null к объекту")},
        {QStringLiteral("cannot convert to object"), QStringLiteral("не удалось преобразовать к объекту")},
        {QStringLiteral("cannot convert to BigInt"), QStringLiteral("не удалось преобразовать к BigInt")},
        {QStringLiteral("invalid BigInt literal"), QStringLiteral("недопустимый литерал BigInt")},
        {QStringLiteral("Cannot mix BigInt and other types, use explicit conversions"), QStringLiteral("Нельзя смешивать BigInt с другими типами, используйте явные преобразования")},
        {QStringLiteral("Cannot assign to read-only property"), QStringLiteral("Невозможно присвоить значение свойству, доступному только для чтения")},
        {QStringLiteral("Maximum call stack size exceeded"), QStringLiteral("Превышен максимальный размер стека вызовов")},
        {QStringLiteral("Invalid array length"), QStringLiteral("Недопустимая длина массива")},
        {QStringLiteral("invalid string length"), QStringLiteral("недопустимая длина строки")},
        {QStringLiteral("invalid 'in' operand"), QStringLiteral("недопустимый операнд 'in'")},
        {QStringLiteral("invalid 'instanceof' right operand"), QStringLiteral("недопустимый правый операнд 'instanceof'")},
        {QStringLiteral("Getter must be a function"), QStringLiteral("Геттер должен быть функцией")},
        {QStringLiteral("Setter must be a function"), QStringLiteral("Сеттер должен быть функцией")},
        {QStringLiteral("Object.defineProperties called on non-object"), QStringLiteral("Object.defineProperties вызван не на объекте")},
        {QStringLiteral("object prototype may only be an Object or null"), QStringLiteral("прототипом объекта может быть только объект или null")},
        {QStringLiteral("toString() radix argument must be between 2 and 36"), QStringLiteral("аргумент системы счисления toString() должен быть от 2 до 36")},
        {QStringLiteral("invalid code point"), QStringLiteral("недопустимая кодовая точка")},
        {QStringLiteral("invalid repeat count"), QStringLiteral("недопустимое количество повторений")},
        {QStringLiteral("invalid base64 string"), QStringLiteral("недопустимая строка base64")},
        {QStringLiteral("invalid hex string"), QStringLiteral("недопустимая шестнадцатеричная строка")},
        {QStringLiteral("regexp must have the 'g' flag"), QStringLiteral("регулярное выражение должно иметь флаг 'g'")},
        {QStringLiteral("invalid regular expression"), QStringLiteral("неверное регулярное выражение")},
        {QStringLiteral("invalid regular expression flags"), QStringLiteral("недопустимые флаги регулярного выражения")},
        {QStringLiteral("revoked proxy"), QStringLiteral("proxy отозван")},
        {QStringLiteral("circular reference"), QStringLiteral("циклическая ссылка")},
        {QStringLiteral("circular prototype chain"), QStringLiteral("циклическая цепочка прототипов")},
        {QStringLiteral("ArrayBuffer is detached"), QStringLiteral("ArrayBuffer отсоединён")},
        {QStringLiteral("invalid typed array index"), QStringLiteral("недопустимый индекс типизированного массива")},
        {QStringLiteral("out of memory"), QStringLiteral("недостаточно памяти")},
        {QStringLiteral("out of memory in regexp execution"), QStringLiteral("недостаточно памяти при выполнении регулярного выражения")},
        {QStringLiteral("interrupted"), QStringLiteral("выполнение скрипта прервано")},
        {QStringLiteral("property is not configurable"), QStringLiteral("свойство не настраивается")},
        {QStringLiteral("object is not extensible"), QStringLiteral("объект не расширяем")},

        // -- libregexp (re_parse_error) --
        {QStringLiteral("nothing to repeat"), QStringLiteral("нечего повторять")},
        {QStringLiteral("syntax error"), QStringLiteral("синтаксическая ошибка")},
        {QStringLiteral("invalid escape sequence in regular expression"), QStringLiteral("недопустимая escape-последовательность в регулярном выражении")},
        {QStringLiteral("extraneous characters at the end"), QStringLiteral("лишние символы в конце")},
        {QStringLiteral("stack overflow"), QStringLiteral("переполнение стека")},

        // -- r16 reachable: parser / syntax (js_parse_error) --
        {QStringLiteral("\"use strict\" not allowed in function with default or destructuring parameter"), QStringLiteral("'use strict' не разрешён в функции с параметром по умолчанию или деструктурирующим параметром")},
        {QStringLiteral("'for await' loop should be used with 'of'"), QStringLiteral("цикл 'for await' должен использоваться с 'of'")},
        {QStringLiteral("'for of' expression cannot start with 'async'"), QStringLiteral("выражение 'for of' не может начинаться с 'async'")},
        {QStringLiteral("immutable prototype object 'Object.prototype' cannot have its prototype set"), QStringLiteral("объект 'Object.prototype' с неизменяемым прототипом: прототип не может быть установлен")},
        {QStringLiteral("'using' expected"), QStringLiteral("ожидается 'using'")},
        {QStringLiteral("await using declaration is not allowed in this context"), QStringLiteral("объявление await using не разрешено в этом контексте")},
        {QStringLiteral("duplicate import binding"), QStringLiteral("дублирующаяся привязка импорта")},
        {QStringLiteral("duplicate with key"), QStringLiteral("дублирующийся ключ в with")},
        {QStringLiteral("expected '}' after template expression"), QStringLiteral("ожидается '}' после выражения в шаблоне")},
        {QStringLiteral("for await is only valid in asynchronous functions"), QStringLiteral("for await допустим только в асинхронных функциях")},
        {QStringLiteral("'super' keyword unexpected here"), QStringLiteral("неожиданное ключевое слово 'super'")},
        {QStringLiteral("illegal export name"), QStringLiteral("недопустимое имя экспорта")},
        {QStringLiteral("invalid argument name in strict code"), QStringLiteral("недопустимое имя аргумента в строгом коде")},
        {QStringLiteral("invalid export syntax"), QStringLiteral("недопустимый синтаксис экспорта")},
        {QStringLiteral("invalid first character of private name"), QStringLiteral("недопустимый первый символ приватного имени")},
        {QStringLiteral("invalid function name in strict code"), QStringLiteral("недопустимое имя функции в строгом коде")},
        {QStringLiteral("invalid group"), QStringLiteral("недопустимая группа")},
        {QStringLiteral("invalid import binding"), QStringLiteral("недопустимая привязка импорта")},
        {QStringLiteral("invalid number of arguments for getter or setter"), QStringLiteral("недопустимое число аргументов для геттера или сеттера")},
        {QStringLiteral("invalid variable name in strict mode"), QStringLiteral("недопустимое имя переменной в строгом режиме")},
        {QStringLiteral("meta expected"), QStringLiteral("ожидается meta")},
        {QStringLiteral("missing binding pattern"), QStringLiteral("отсутствует шаблон привязки")},
        {QStringLiteral("private class field forbidden after super"), QStringLiteral("приватное поле класса запрещено после super")},
        {QStringLiteral("string export name only allowed with 'from' clause"), QStringLiteral("строковое имя экспорта разрешено только с предложением 'from'")},
        {QStringLiteral("template literal cannot appear in an optional chain"), QStringLiteral("шаблонная строка не может встречаться в опциональной цепочке")},
        {QStringLiteral("unparenthesized unary expression can't appear on the left-hand side of '**'"), QStringLiteral("унарное выражение без скобок не может стоять в левой части '**'")},
        {QStringLiteral("unsupported reference to 'super'"), QStringLiteral("неподдерживаемая ссылка на 'super'")},
        {QStringLiteral("using declaration is not allowed at the top level of a script"), QStringLiteral("объявление using не разрешено на верхнем уровне скрипта")},
        {QStringLiteral("using declaration is not allowed in this context"), QStringLiteral("объявление using не разрешено в этом контексте")},
        {QStringLiteral("using declaration not allowed in for-in"), QStringLiteral("объявление using не разрешено в for-in")},

        // -- r16 reachable: runtime (JS_Throw* families, probe-confirmed or code-read) --
        {QStringLiteral("'this' can be initialized only once"), QStringLiteral("'this' может быть инициализирован только один раз")},
        {QStringLiteral(".size is not a legal size"), QStringLiteral(".size не является допустимым размером")},
        {QStringLiteral(".size is undefined"), QStringLiteral(".size не определён")},
        {QStringLiteral("abstract class not constructable"), QStringLiteral("абстрактный класс не является конструируемым")},
        {QStringLiteral("already running"), QStringLiteral("уже выполняется")},
        {QStringLiteral("array buffer is not resizable"), QStringLiteral("ArrayBuffer не поддерживает изменение размера")},
        {QStringLiteral("Array too long"), QStringLiteral("слишком длинный массив")},
        {QStringLiteral("ArrayBuffer is detached or resized"), QStringLiteral("ArrayBuffer отсоединён или изменён в размере")},
        {QStringLiteral("ArrayBuffer is immutable"), QStringLiteral("ArrayBuffer неизменяем")},
        {QStringLiteral("bad normalization form"), QStringLiteral("неверная форма нормализации")},
        {QStringLiteral("undersized option must be 'allow-partial' or 'only-full'"), QStringLiteral("опция undersized должна быть 'allow-partial' или 'only-full'")},
        {QStringLiteral("BigInt values are forbidden in JSON.stringify"), QStringLiteral("BigInt запрещён в JSON.stringify")},
        {QStringLiteral("bigint argument with unary +"), QStringLiteral("аргумент bigint с унарным +")},
        {QStringLiteral("BigInt division by zero"), QStringLiteral("деление BigInt на ноль")},
        {QStringLiteral("BigInt is too large"), QStringLiteral("BigInt слишком велик")},
        {QStringLiteral("BigInt is too large to allocate"), QStringLiteral("BigInt слишком велик для выделения памяти")},
        {QStringLiteral("BigInt negative exponent"), QStringLiteral("отрицательная степень BigInt")},
        {QStringLiteral("BigInt operands are forbidden for >>>"), QStringLiteral("операнды BigInt запрещены для >>>")},
        {QStringLiteral("cannot be called"), QStringLiteral("не может быть вызван")},
        {QStringLiteral("cannot block in this thread"), QStringLiteral("блокировка невозможна в этом потоке")},
        {QStringLiteral("cannot convert BigInt to number"), QStringLiteral("не удалось преобразовать BigInt к числу")},
        {QStringLiteral("cannot convert NaN or Infinity to BigInt"), QStringLiteral("не удалось преобразовать NaN или Infinity к BigInt")},
        {QStringLiteral("cannot convert symbol to number"), QStringLiteral("не удалось преобразовать symbol к числу")},
        {QStringLiteral("cannot convert symbol to string"), QStringLiteral("не удалось преобразовать symbol к строке")},
        {QStringLiteral("cannot convert to BigInt: not an integer"), QStringLiteral("не удалось преобразовать к BigInt: значение не является целым числом")},
        {QStringLiteral("cannot delete a private class field"), QStringLiteral("нельзя удалить приватное поле класса")},
        {QStringLiteral("cannot freeze resizable typed array"), QStringLiteral("нельзя заморозить типизированный массив с изменяемым размером")},
        {QStringLiteral("cannot invoke a running iterator"), QStringLiteral("нельзя вызвать работающий итератор")},
        {QStringLiteral("Cannot prevent extensions"), QStringLiteral("Невозможно запретить расширения")},
        {QStringLiteral("could not delete property"), QStringLiteral("не удалось удалить свойство")},
        {QStringLiteral("Date value is NaN"), QStringLiteral("значение даты - NaN")},
        {QStringLiteral("derived class constructor must return an object or undefined"), QStringLiteral("конструктор производного класса должен возвращать объект или undefined")},
        {QStringLiteral("DisposableStack has been disposed"), QStringLiteral("DisposableStack уже освобождён")},
        {QStringLiteral("dispose method is not a function"), QStringLiteral("метод dispose не является функцией")},
        {QStringLiteral("empty array"), QStringLiteral("пустой массив")},
        {QStringLiteral("empty iterator"), QStringLiteral("пустой итератор")},
        {QStringLiteral("Error.prototype.stack setter called on the home object"), QStringLiteral("сеттер Error.prototype.stack вызван на home-объекте")},
        {QStringLiteral("Error.prototype.stack setter expects a string"), QStringLiteral("сеттер Error.prototype.stack ожидает строку")},
        {QStringLiteral("expected string"), QStringLiteral("ожидается строка")},
        {QStringLiteral("expected string for alphabet"), QStringLiteral("ожидается строка для alphabet")},
        {QStringLiteral("expected string for lastChunkHandling"), QStringLiteral("ожидается строка для lastChunkHandling")},
        {QStringLiteral("flags must be undefined"), QStringLiteral("flags должно быть undefined")},
        {QStringLiteral("growable SharedArrayBuffer requires SAB allocator hooks"), QStringLiteral("растущему SharedArrayBuffer требуются хуки аллокатора SAB")},
        {QStringLiteral("held value cannot be the target"), QStringLiteral("удерживаемое значение не может быть целью")},
        {QStringLiteral("integer TypedArray expected"), QStringLiteral("ожидается целочисленный TypedArray")},
        {QStringLiteral("invalid alphabet"), QStringLiteral("неверный алфавит")},
        {QStringLiteral("invalid array buffer length"), QStringLiteral("недопустимая длина ArrayBuffer")},
        {QStringLiteral("invalid array buffer max length"), QStringLiteral("недопустимая максимальная длина ArrayBuffer")},
        {QStringLiteral("invalid array index"), QStringLiteral("недопустимый индекс массива")},
        {QStringLiteral("invalid brand on object"), QStringLiteral("недопустимый brand на объекте")},
        {QStringLiteral("invalid byteLength"), QStringLiteral("недопустимый byteLength")},
        {QStringLiteral("invalid byteOffset"), QStringLiteral("недопустимый byteOffset")},
        {QStringLiteral("invalid byteOffset or byteLength"), QStringLiteral("недопустимые byteOffset или byteLength")},
        {QStringLiteral("invalid hint"), QStringLiteral("недопустимый hint")},
        {QStringLiteral("invalid lastChunkHandling option"), QStringLiteral("недопустимая опция lastChunkHandling")},
        {QStringLiteral("invalid length"), QStringLiteral("недопустимая длина")},
        {QStringLiteral("invalid max array buffer length"), QStringLiteral("недопустимая максимальная длина ArrayBuffer")},
        {QStringLiteral("invalid number of digits"), QStringLiteral("недопустимое число цифр")},
        {QStringLiteral("invalid offset"), QStringLiteral("недопустимое смещение")},
        {QStringLiteral("invalid property access"), QStringLiteral("недопустимый доступ к свойству")},
        {QStringLiteral("Invalid property descriptor. Cannot both specify accessors and a value or writable attribute"), QStringLiteral("Недопустимый дескриптор свойства. Нельзя одновременно указать аксессоры и значение или атрибут writable")},
        {QStringLiteral("invalid rawJSON string"), QStringLiteral("недопустимая строка rawJSON")},
        {QStringLiteral("invalid target"), QStringLiteral("недопустимая цель")},
        {QStringLiteral("invalid unregister token"), QStringLiteral("недопустимый токен отмены регистрации")},
        {QStringLiteral("iterator does not have a throw method"), QStringLiteral("итератор не имеет метода throw")},
        {QStringLiteral("Iterator.from called on non-object"), QStringLiteral("Iterator.from вызван не на объекте")},
        {QStringLiteral("length out of bounds"), QStringLiteral("длина вне допустимых границ")},
        {QStringLiteral("must be positive"), QStringLiteral("должно быть положительным")},
        {QStringLiteral("new ArrayBuffer is too small"), QStringLiteral("новый ArrayBuffer слишком мал")},
        {QStringLiteral("not a BigInt"), QStringLiteral("не является BigInt")},
        {QStringLiteral("not a boolean"), QStringLiteral("не является boolean")},
        {QStringLiteral("not a Date object"), QStringLiteral("не является объектом Date")},
        {QStringLiteral("not a number"), QStringLiteral("не является числом")},
        {QStringLiteral("not a SharedArrayBuffer TypedArray"), QStringLiteral("не является TypedArray на SharedArrayBuffer")},
        {QStringLiteral("not a string"), QStringLiteral("не является строкой")},
        {QStringLiteral("not a symbol"), QStringLiteral("не является symbol")},
        {QStringLiteral("not a TypedArray"), QStringLiteral("не является TypedArray")},
        {QStringLiteral("not a Uint8Array"), QStringLiteral("не является Uint8Array")},
        {QStringLiteral("not an AsyncGenerator object"), QStringLiteral("не является объектом AsyncGenerator")},
        {QStringLiteral("not an integral number"), QStringLiteral("не является целым числом")},
        {QStringLiteral("null or undefined are forbidden"), QStringLiteral("null и undefined запрещены")},
        {QStringLiteral("object needs toISOString method"), QStringLiteral("объекту требуется метод toISOString")},
        {QStringLiteral("operand 'prototype' property is not an object"), QStringLiteral("свойство 'prototype' операнда не является объектом")},
        {QStringLiteral("out of bounds"), QStringLiteral("выход за границы")},
        {QStringLiteral("out-of-bounds access"), QStringLiteral("доступ за пределами границ")},
        {QStringLiteral("parent class must be a constructor"), QStringLiteral("родительский класс должен быть конструктором")},
        {QStringLiteral("parent prototype must be an object or null"), QStringLiteral("прототип родителя должен быть объектом или null")},
        {QStringLiteral("promise self resolution"), QStringLiteral("промис не может разрешиться сам в себя")},
        {QStringLiteral("Property description must be an object"), QStringLiteral("описание свойства должно быть объектом")},
        {QStringLiteral("RegExp exec method must return an object or null"), QStringLiteral("метод exec регулярного выражения должен возвращать объект или null")},
        {QStringLiteral("regexp not supported"), QStringLiteral("регулярное выражение не поддерживается")},
        {QStringLiteral("resolving function already set"), QStringLiteral("разрешающая функция уже установлена")},
        {QStringLiteral("string too long"), QStringLiteral("слишком длинная строка")},
        {QStringLiteral("cannot convert object to primitive value"), QStringLiteral("не удалось преобразовать объект к примитиву")},
        {QStringLiteral("TypedArray length is too small"), QStringLiteral("длина TypedArray слишком мала")},
        {QStringLiteral("value has no property"), QStringLiteral("значение не имеет свойств")},
        {QStringLiteral("value is not disposable"), QStringLiteral("значение не является освобождаемым")},

        // -- r16 reachable: modules (parse/link, import attributes, namespace) --
        {QStringLiteral("cannot freeze module namespace"), QStringLiteral("нельзя заморозить пространство имён модуля")},
        {QStringLiteral("cannot seal module namespace"), QStringLiteral("нельзя запечатать пространство имён модуля")},
        {QStringLiteral("module attribute values must be strings"), QStringLiteral("значения атрибутов модуля должны быть строками")},
        {QStringLiteral("options must be an object"), QStringLiteral("options должно быть объектом")},
        {QStringLiteral("options.with must be an object"), QStringLiteral("options.with должно быть объектом")},

        // -- r16 reachable: proxy invariant violations --
        {QStringLiteral("proxy preventExtensions handler returned false"), QStringLiteral("proxy: обработчик preventExtensions вернул false")},
        {QStringLiteral("proxy: cannot set property"), QStringLiteral("proxy: не удалось установить свойство")},
        {QStringLiteral("proxy: defineProperty exception"), QStringLiteral("proxy: исключение в defineProperty")},
        {QStringLiteral("proxy: duplicate property"), QStringLiteral("proxy: дублирующееся свойство")},
        {QStringLiteral("proxy: inconsistent defineProperty"), QStringLiteral("proxy: несогласованный defineProperty")},
        {QStringLiteral("proxy: inconsistent deleteProperty"), QStringLiteral("proxy: несогласованный deleteProperty")},
        {QStringLiteral("proxy: inconsistent get"), QStringLiteral("proxy: несогласованный get")},
        {QStringLiteral("proxy: inconsistent getOwnPropertyDescriptor"), QStringLiteral("proxy: несогласованный getOwnPropertyDescriptor")},
        {QStringLiteral("proxy: inconsistent has"), QStringLiteral("proxy: несогласованный has")},
        {QStringLiteral("proxy: inconsistent isExtensible"), QStringLiteral("proxy: несогласованный isExtensible")},
        {QStringLiteral("proxy: inconsistent preventExtensions"), QStringLiteral("proxy: несогласованный preventExtensions")},
        {QStringLiteral("proxy: inconsistent prototype"), QStringLiteral("proxy: несогласованный prototype")},
        {QStringLiteral("proxy: inconsistent set"), QStringLiteral("proxy: несогласованный set")},
        {QStringLiteral("proxy: ownKeys must return an object"), QStringLiteral("proxy: ownKeys должен возвращать объект")},
        {QStringLiteral("proxy: properties must be strings or symbols"), QStringLiteral("proxy: свойства должны быть строками или symbol")},
        {QStringLiteral("proxy: property not present in target was returned by non-extensible proxy"), QStringLiteral("proxy: нерасширяемый proxy вернул свойство, отсутствующее в цели")},
        {QStringLiteral("proxy: target property must be present in proxy ownKeys"), QStringLiteral("proxy: свойство цели должно присутствовать в ownKeys proxy")},

        // -- r16 reachable: libregexp (re_parse_error) --
        {QStringLiteral("duplicate group name"), QStringLiteral("дублирующееся имя группы")},
        {QStringLiteral("expecting '{' after \\p"), QStringLiteral("ожидается '{' после \\p")},
        {QStringLiteral("expecting '{' after \\q"), QStringLiteral("ожидается '{' после \\q")},
        {QStringLiteral("expecting group name"), QStringLiteral("ожидается имя группы")},
        {QStringLiteral("group name not defined"), QStringLiteral("имя группы не определено")},
        {QStringLiteral("invalid character in class in regular expression"), QStringLiteral("недопустимый символ в классе символов регулярного выражения")},
        {QStringLiteral("invalid class range"), QStringLiteral("недопустимый диапазон класса")},
        {QStringLiteral("invalid class set operation in regular expression"), QStringLiteral("недопустимая операция над классом в регулярном выражении")},
        {QStringLiteral("invalid decimal escape in regular expression"), QStringLiteral("недопустимый десятичный escape в регулярном выражении")},
        {QStringLiteral("invalid group name"), QStringLiteral("недопустимое имя группы")},
        {QStringLiteral("invalid modifiers"), QStringLiteral("недопустимые модификаторы")},
        {QStringLiteral("invalid operation in regular expression"), QStringLiteral("недопустимая операция в регулярном выражении")},
        {QStringLiteral("invalid repetition count"), QStringLiteral("недопустимое количество повторений")},
        {QStringLiteral("malformed unicode char"), QStringLiteral("некорректный unicode-символ")},
        {QStringLiteral("negated character class with strings in regular expression debu"), QStringLiteral("отрицательный символьный класс со строками в регулярном выражении")},
        {QStringLiteral("too many captures"), QStringLiteral("слишком много групп захвата")},
        {QStringLiteral("too many named groups"), QStringLiteral("слишком много именованных групп")},
        {QStringLiteral("unexpected end"), QStringLiteral("неожиданный конец")},
        {QStringLiteral("unexpected line terminator in regexp"), QStringLiteral("неожиданный перевод строки в регулярном выражении")},
        {QStringLiteral("unknown unicode general category"), QStringLiteral("неизвестная общая категория unicode")},
        {QStringLiteral("unknown unicode property name"), QStringLiteral("неизвестное имя свойства unicode")},
        {QStringLiteral("unknown unicode property value"), QStringLiteral("неизвестное значение свойства unicode")},
        {QStringLiteral("unknown unicode script"), QStringLiteral("неизвестная письменность unicode")},

        // -- r16 reachable: host C++ API paths (JS_PROP_THROW out of setProperty) --
        {QStringLiteral("cannot create numeric index in typed array"), QStringLiteral("нельзя создать числовой индекс в типизированном массиве")},
        {QStringLiteral("negative index in typed array"), QStringLiteral("отрицательный индекс в типизированном массиве")},
        {QStringLiteral("no setter for property"), QStringLiteral("нет сеттера для свойства")},
        {QStringLiteral("non-integer index in typed array"), QStringLiteral("нецелочисленный индекс в типизированном массиве")},
        {QStringLiteral("not configurable"), QStringLiteral("не настраивается")},
        {QStringLiteral("out-of-bounds index in typed array"), QStringLiteral("индекс вне границ в типизированном массиве")},
        {QStringLiteral("out-of-bounds numeric index"), QStringLiteral("числовой индекс вне границ")},
        {QStringLiteral("setter is forbidden"), QStringLiteral("сеттер запрещён")},

        // -- r16 reachable: DOMException bodies (btoa/atob) --
        {QStringLiteral("String contains an invalid character"), QStringLiteral("Строка содержит недопустимый символ")},
        {QStringLiteral("The string to be decoded is not correctly encoded"), QStringLiteral("Декодируемая строка закодирована некорректно")},
    };
    for (const ExactRule& r : exact) {
        if (body.compare(r.en, Qt::CaseInsensitive) == 0)
            return prefix + r.ru;
    }

    // Formats with variable parts: fully anchored regexes; the first full
    // match wins and carries its captured groups into the translation.
    struct ParamRule { QRegularExpression regex; QString replacement; };
    static const QList<ParamRule> param = {
        {QRegularExpression(QStringLiteral(R"(^expecting '([^']+)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(ожидается '\1')")},
        {QRegularExpression(QStringLiteral(R"(^unexpected token: '([^']+)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(неожиданный токен: '\1')")},
        {QRegularExpression(QStringLiteral(R"(^unexpected token '([^']+)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(неожиданный токен '\1')")},
        // The token capture may be empty: quickjs-ng prints the RAW SOURCE
        // SLICE of the token, and an expression-position EOF reaches this
        // default branch unspecialized, printing ''. The sibling slice
        // formats (js_parse_expect's default, the JSON value token)
        // special-case EOF upstream, so their captures stay non-empty.
        {QRegularExpression(QStringLiteral(R"(^unexpected token in expression: '([^']*)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(неожиданный токен в выражении: '\1')")},
        {QRegularExpression(QStringLiteral(R"(^Unexpected identifier '([^']+)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(неожиданный идентификатор '\1')")},
        {QRegularExpression(QStringLiteral(R"(^Invalid (\w+) escape sequence$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(Недопустимая \1 escape-последовательность)")},
        {QRegularExpression(QStringLiteral(R"(^'([^']+)' is a reserved identifier$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"('\1' - зарезервированный идентификатор)")},
        {QRegularExpression(QStringLiteral(R"(^unsupported keyword: (.+)$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(неподдерживаемое ключевое слово: \1)")},
        {QRegularExpression(QStringLiteral(R"(^(.+) are not allowed in (.+)$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(\1 не разрешены в \2)")},
        {QRegularExpression(QStringLiteral(R"(^redeclaration of '([^']+)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(повторное объявление '\1')")},
        // Quoted atom names accept the empty string property key ('' is a
        // legal key); the read/set property rules below share the class.
        {QRegularExpression(QStringLiteral(R"(^'([^']*)' is read-only$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"('\1' - только для чтения)")},
        {QRegularExpression(QStringLiteral(R"(^(.+) is not initialized$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(\1 не инициализирован)")},
        {QRegularExpression(QStringLiteral(R"(^'?([\w.$]+)'? is not defined$)"), QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption), QStringLiteral(R"(\1 не определён)")},
        {QRegularExpression(QStringLiteral(R"(^Cannot read property '([^']*)' of (null|undefined)$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(Невозможно прочитать свойство '\1' из \2)")},
        {QRegularExpression(QStringLiteral(R"(^Cannot set property '([^']*)' of (null|undefined)$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(Невозможно установить свойство '\1' для \2)")},
        {QRegularExpression(QStringLiteral(R"(^'?([\w.$]+)'? is not a function$)"), QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption), QStringLiteral(R"(\1 не является функцией)")},
        {QRegularExpression(QStringLiteral(R"(^'?([\w.$]+)'? is not iterable$)"), QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption), QStringLiteral(R"(\1 не является итерируемым)")},
        {QRegularExpression(QStringLiteral(R"(^'?([\w.$]+)'? is not a constructor$)"), QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption), QStringLiteral(R"(\1 не является конструктором)")},
        {QRegularExpression(QStringLiteral(R"(^'?([\w.$]+)'? is not an object$)"), QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption), QStringLiteral(R"(\1 не является объектом)")},
        {QRegularExpression(QStringLiteral(R"(^could not load module filename '([^']+)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(не удалось загрузить файл модуля '\1')")},
        {QRegularExpression(QStringLiteral(R"(^could not load module '([^']+)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(не удалось загрузить модуль '\1')")},
        {QRegularExpression(QStringLiteral(R"(^Could not find export '([^']+)' in module '([^']+)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(Не удалось найти экспорт '\1' в модуле '\2')")},
        {QRegularExpression(QStringLiteral(R"(^circular reference when looking for export '([^']+)' in module '([^']+)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(циклическая ссылка при поиске экспорта '\1' в модуле '\2')")},
        {QRegularExpression(QStringLiteral(R"(^circular import: binding '([^']+)' is not resolvable in module '([^']+)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(циклический импорт: привязка '\1' не разрешается в модуле '\2')")},
        {QRegularExpression(QStringLiteral(R"(^(.+) in JSON at position (\d+) \(line (\d+) column (\d+)\)$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(\1 в JSON на позиции \2 (строка \3, столбец \4))")},
        {QRegularExpression(QStringLiteral(R"(^too many arguments in function call \(only (\d+) allowed\)$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(слишком много аргументов в вызове функции (допустимо не более \1))")},
        {QRegularExpression(QStringLiteral(R"(^a declaration in the head of a for-(\w+) loop can't have an initializer$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(объявление в заголовке цикла for-\1 не может иметь инициализатор)")},

        // -- r16 reachable: parametrized formats (selection report; the
        // engine's placeholder values are carried into the translation) --
        {QRegularExpression(QStringLiteral(R"(^too many parameters in function definition \(only (\d+) allowed\)$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(слишком много параметров в определении функции (допустимо не более \1))")},
        {QRegularExpression(QStringLiteral(R"(^too many properties \(only (\d+) allowed\)$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(слишком много свойств (допустимо не более \1))")},
        {QRegularExpression(QStringLiteral(R"(^too many captured variables \(only (\d+) allowed\)$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(слишком много захватываемых переменных (допустимо не более \1))")},
        {QRegularExpression(QStringLiteral(R"(^too many variables declared \(only (\d+) allowed\)$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(слишком много объявленных переменных (допустимо не более \1))")},
        {QRegularExpression(QStringLiteral(R"(^too many closure variables used \(only (\d+) allowed\)$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(использовано слишком много переменных замыкания (допустимо не более \1))")},
        {QRegularExpression(QStringLiteral(R"(^(.+) is not an integral number$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(\1 не является целым числом)")},
        {QRegularExpression(QStringLiteral(R"(^(.+) object expected$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(ожидается объект \1)")},
        {QRegularExpression(QStringLiteral(R"(^(.+) out of range$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(\1 вне допустимого диапазона)")},
        {QRegularExpression(QStringLiteral(R"(^invalid value used as (.+) key$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(недопустимое значение использовано как ключ \1)")},
        {QRegularExpression(QStringLiteral(R"(^private class field '(.+)' does not exist$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(приватное поле класса '\1' не существует)")},
        {QRegularExpression(QStringLiteral(R"(^private class field '(.+)' already exists$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(приватное поле класса '\1' уже существует)")},
        {QRegularExpression(QStringLiteral(R"(^undefined private field '(.+)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(приватное поле класса '\1' не определено)")},
        {QRegularExpression(QStringLiteral(R"(^invalid array index: (-?\d+)$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(недопустимый индекс массива: \1)")},
        {QRegularExpression(QStringLiteral(R"(^duplicate exported name '(.+)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(дублирующееся имя экспорта '\1')")},
        {QRegularExpression(QStringLiteral(R"(^exported variable '(.+)' does not exist$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(экспортируемая переменная '\1' не существует)")},
        {QRegularExpression(QStringLiteral(R"(^export '(.+)' in module '(.+)' is ambiguous$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(экспорт '\1' в модуле '\2' неоднозначен)")},
        {QRegularExpression(QStringLiteral(R"(^duplicate modifier: '(.)'$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(дублирующийся модификатор: '\1')")},
        {QRegularExpression(QStringLiteral(R"(^Unexpected token '(\\u[0-9a-fA-F]{4})' in JSON$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(Неожиданный токен '\1' в JSON)")},
        {QRegularExpression(QStringLiteral(R"(^Unexpected token '(\\x[0-9a-fA-F]{2})' in JSON$)"), QRegularExpression::CaseInsensitiveOption), QStringLiteral(R"(Неожиданный токен '\1' в JSON)")},
    };
    for (const ParamRule& r : param) {
        QString translated = body;
        translated.replace(r.regex, r.replacement);
        if (translated != body)
            return prefix + translated;
    }

    return errorMessage;
}
