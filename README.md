# QuickJSEngine

**English** | [Русский](README_RU.md)

**QuickJSEngine** is a lightweight JavaScript engine for Qt, designed as an alternative to **QJSEngine** for console applications or widget-based (QtWidgets) applications that do not use the QtQml library. The project is a convenient C++ wrapper around the modern [quickjs-ng](https://github.com/quickjs-ng/quickjs) engine.

## Why JavaScript in C++ code?

Personally, I use JavaScript to add automation to my applications. The user can write a script on their own that adds a reaction in the program to some event (I write monitoring software).

I once used the **QtScript** module for this, which is based on JavaScriptCore (the WebKit engine) and has not been updated for a long time. It was replaced by **QJSEngine** (the V4 engine), but **QJSEngine** is an integral part of the QtQml module. Using **QJSEngine** drags in QML dependencies, which is excessive for purely console or widget applications. **QuickJSEngine** solves this problem by offering an independent, fast and modern JavaScript engine.

## The core: quickjs-ng

The core is **quickjs-ng** (ng — next generation) — a fork of the original QuickJS by Fabrice Bellard and Charlie Gordon, actively developed by the community.
* Supports modern JavaScript standards (ES2023+).
* A relatively compact and very fast interpreter.
* The **quickjs-ng** engine is distributed under the [MIT](https://opensource.org/license/mit) license.

## Philosophy and differences from QJSEngine

**QuickJSEngine** is a *lightweight* counterpart; it does **not** aim to implement absolutely all of **QJSEngine**'s functionality, since that is incompatible with the lightweight concept. Nor is all of QJSEngine's functionality required: the project targets console applications, not QML graphics. Still, the engine strives to stay as close as possible to the **QJSEngine** API for easy porting of existing code.

**What is not implemented (or implemented differently) compared to QJSEngine:**
* **Object ownership:** in **QJSEngine**, the GC (garbage collector) can delete a C++ object. In QuickJSEngine, C++ objects are never deleted by the JS garbage collector: lifetime is controlled exclusively by C++ code (via `parent` or `delete`), which is safer.
* **Q_GADGET:** passing Q_GADGET structures by value is not supported. Use `QObject*` or `QVariantMap`.
* **Lossy `toVariant()`:** in the default mode, JS-specific types (Map/Set/WeakMap/WeakSet/Promise/RegExp/DataView) and Symbols yield an *invalid* QVariant, where QJSEngine yields an empty `QVariantMap`, a `QRegularExpression` or a descriptive string. Use `toVariant(RetainJSObjects)` for a lossless `QVariant<QQuickJSValue>` wrap.
* **ES modules:** `importModule()` / `registerModule()` follow QJSEngine semantics; where QJSEngine refuses, the ECMAScript specification wins — circular imports, `import.meta`, top-level `await` and dynamic `import()` all work (each of them is a SyntaxError in QJSEngine).
* **Intentionally absent:** the V4 interop layer (`QJSManagedValue`, `QJSPrimitiveValue`, `coerceValue()`, `fromVariant()` — it mirrors the V4 memory model), engine-less `QJSValue(42)` constructors (every value is bound to its engine: thread-safety by design), `isVariant()` / `isUrl()` (deprecated in Qt 6.9 / V4-specific URL objects — Qt value types such as QUrl, QPointF, QSizeF or QRectF convert to `undefined` here, where V4 wraps them into value objects; strings still coerce back into such parameters where Qt's own QVariant conversion accepts them), `uiLanguage()` (JS-driven language switching is out of scope for console applications).
* **Minor divergences:** `newSymbol()` follows ECMA-262 (the `description` is set; V4 leaves it undefined), `console.count()` keys counters by the printed label instead of by script and line number, the `qsTr()` translation context is fixed, and `Object.keys()` invokes C++ getters (a throwing getter fails the enumeration), where QJSEngine never invokes getters during key enumeration.

<details>
<summary>Fine print: exact divergences</summary>

* **ES modules, exact list:** `importModule()` / `registerModule()` are implemented with QJSEngine semantics: a singleton cache keyed by the canonical file path, registered modules matched by the bare specifier, the registered value itself as the default export, a snapshot of enumerable own properties at registration time, `":/..."` Qt resource paths, and a module that threw at top level is not re-executed on the next import. Beyond that, each of the following is a SyntaxError in QJSEngine but works here: circular imports (allowed by the ECMAScript specification), `import.meta` (a plain object per the specification), top-level `await` (ES2022), dynamic `import()` inside `evaluate()` scripts (which can request registered modules too), registered names without a `.mjs` suffix, and a bare specifier that is not a registered module resolving as a file relative to the current working directory. All module-loading failures are `SyntaxError` objects like in QJSEngine, with our own message texts (a missing file is named in the message instead of V4's cryptic `Invalid null URL`). `importModule()` pumps the microtask queue by default (`setAutoProcessPromises(false)` disables it), so modules with a top-level `await` complete synchronously.
* **Error delivery:** exceptions of JS signal handlers are reported (the `uncaughtException` signal, or a `qWarning` when nobody listens) and the signal emission continues, exactly like QJSEngine; `Object.keys()` on a QObject whose C++ getter throws (via `throwError()`) fails with that error, where QJSEngine never invokes getters during key enumeration at all.
* **Unhandled promise rejections:** reported once, at the end of the tick, through the same `uncaughtException` channel (Node.js-like; QJSEngine/V4 has no rejection tracker at all). A rejection handled by a late `.catch()` in the same tick is retracted and never reported. The pending-rejection buffer is capped at 1024 entries: with `setAutoProcessPromises(false)` and a never-drained job queue it would otherwise grow without bound (each entry pins the promise and its reason on the JS heap — a leak invisible to the script). Past the cap the OLDEST buffered rejection is reported immediately to make room, so every rejection is still reported exactly once — the report just arrives earlier than end-of-tick for overflow entries.
* **End-of-tick microtask drain at every top-level entry:** with `setAutoProcessPromises(true)` (the default) every top-level entry into the engine finishes its tick on exit — `evaluate()`, `importModule()`, signal callbacks emitted from C++ AND the light accessors (`property()`, `setProperty()`, `call()`, `toString()`, `toVariant()`, …): a `.then` queued by a getter or setter runs before the accessor returns to the host. A nested (re-entrant) entry never drains — run-to-completion belongs to the outer tick — and a starved entry skips the drain together with its report (the jobs wait for a healthier entry). With `setAutoProcessPromises(false)` the queue is left to the host, as before.
* **Lossy `toVariant()` refusals:** in the default (ConvertJSObjects) mode, Map/Set/WeakMap/WeakSet/Promise/RegExp/DataView yield an *invalid* QVariant, where QJSEngine yields an empty `QVariantMap` (Map/Set/Promise) or a `QRegularExpression` (RegExp). Symbols also yield an invalid QVariant, where QJSEngine yields the descriptive `"Symbol(name)"` string. This is deliberate: a string-shaped variant would silently coerce in metacall conversions (e.g. a nullptr written into a `QObject*` property) instead of throwing a TypeError. Use `toVariant(RetainJSObjects)` for a lossless `QVariant<QQuickJSValue>` wrap (function objects are retained in both modes, like in Qt 6.12).
* **Detached buffers:** `toVariant()` of a detached `ArrayBuffer` (or a TypedArray over one) yields an empty `QByteArray`, like QJSEngine. A view past the end of a live resizable `ArrayBuffer` instead fails the conversion — also V4 parity; quickjs-ng throws the same `TypeError` for both cases, so the buffer is probed through its getter to tell them apart.
* **Date/time conversions:** a valid `QDateTime`, `QDate` or `QTime` converts to a real `Date` (epoch milliseconds), an invalid one to an Invalid Date — V4 parity. `QTime` is anchored exactly like V4: the Date is the local `QDateTime(1971-04-01, time)` (a DST-transition-free window picked by qtdeclarative for time-without-a-date), so the epoch depends on the timezone, and `toVariant()` of such a Date returns a `QDateTime`, not a `QTime` — both are inherited V4 warts. A valid `QDate` anchors the UTC midnight of that date, exactly like V4 (`startOfDay(QTimeZone::utc())` in qv4dateobject.cpp), so the epoch is timezone-independent. The reverse direction matches V4 too: a `Date` narrows to a `QDate` through its local date with the QTBUG-92466 exception (an instant that is exactly the UTC midnight of a day whose local wall time falls on the previous day — a negative-offset zone — yields the UTC date, so date-only strings and `QDate`-anchored Dates round-trip), to a `QTime` through the local time-of-day; an invalid (NaN) `Date` yields the invalid target value silently, without a TypeError, in every date/time slot.
* **Dynamic properties (wrapper extension):** assigning a property the wrapped QObject does not declare creates a C++ dynamic property on that object (through `QObject::setProperty`). QJSEngine does NOT do this — it keeps unknown writes as plain JS properties on the wrapper object, invisible to C++ (probed against live Qt 6.12); the C++-visible mirror is a deliberate extension of this wrapper. `undefined` removes the dynamic property (the counterpart of a JS property deletion), `null` stores a null-marker QVariant that reads back as JS `null`, and a value that cannot be represented as a QVariant at all (a Symbol, a RegExp, a Promise) throws a TypeError instead of silently deleting the property. The mirror takes plain own-name writes only: an inherited accessor (a setter on a prototype, `__proto__` included) runs like on an ordinary object, a symbol-keyed write stays a JS property of the wrapper, and a non-extensible wrapper rejects a new dynamic property — matching QJSEngine in all three cases.
* **Host-side error translation (`translateJsError()`, wrapper extension):** the engine itself reports messages verbatim (QJSEngine parity: `uncaughtException` and `toString()` keep the engine's own English). For user-facing display the host can pass a message through the free function `translateJsError()` (`src/JsErrorTranslator.h`): it recognizes practically all quickjs-ng 0.19 message formats that are reachable through this wrapper's entry points (parser, runtime, modules, regexp, proxy invariants, DOMException bodies; dead engine texts such as serialization or bytecode-verifier errors are deliberately not covered) plus this wrapper's module-loading texts, and returns a Russian rendering, keeping the `ErrorClass:` prefix and passing unrecognized messages through unchanged. Matching is anchored — a rule matches the message body in full, no substring corruption — and case-insensitive; the table is pinned to the vendored engine version and should be re-verified on upgrades.
* **`null`/`undefined` property writes (V4 parity):** meta-property writes coerce JS `null`/`undefined` through the same strict table QJSEngine uses (probed against live Qt 6.12), not through the JS valueOf/ToNumber machinery. `undefined` throws `"Cannot assign [undefined] to <type>"` for every property type except a QVariant-typed property, which accepts it as an invalid QVariant. `null` writes the type's null value where QJSEngine accepts one — a null `QString`/`QByteArray`, `false` for bool, `0` for double/float, an empty `QStringList`, a `nullptr` for `QObject*`, a `std::nullptr_t` QVariant for a QVariant-typed property (it reads back as JS `null`) — and throws `"Cannot assign std::nullptr_t to <type>"` everywhere else (integers, dates, QChar, containers). Method ARGUMENTS follow plain JS coercion instead, exactly like V4: `null` coerces to a null `QString`/`QByteArray` (not to the `"null"` string), `undefined` to the `"undefined"` string, and numbers through ToNumber.
* **Failed numeric coercions keep the user's exception (V4 parity):** a JS value that fails numeric conversion on its way into an `int`/`double`/`float` property or method argument — an object whose `valueOf()`/`toString()` throws, a `Symbol`, a `BigInt` — propagates the ORIGINAL JS exception (probed against live Qt 6.12: V4's double/float property paths and all argument paths do exactly this). A coercion that succeeds assigns normally: an object with a returning `valueOf()` writes the number, a `valueOf`-less plain object and a QObject wrapper both coerce to `NaN` in floating-point slots without a TypeError. Divergence kept: V4's `int` property set-path rejects ANY object outright with `"Cannot assign QJSValue to int"` (no valueOf call at all), while this wrapper runs the full ECMAScript coercion there too — the wrapper's uniform coercion contract.
* **Embedded NULs in property names:** JS property names may contain U+0000. The `QQuickJSValue` and engine `setProperty()` overloads taking a `QByteArray`, and the object→`QVariantMap` conversion, keep such names whole (V4 parity, probed: two keys differing only past the NUL stay two map entries); a `const char*` name stops at its terminating NUL by definition.
* **Proxied values in `toVariant()` (V4 parity):** a `Proxy` is never punched through during QVariant conversion — `new Proxy([1,2,3], {}).toVariant()` is an index-keyed `QVariantMap` (`{"0":1,...}`), not a list, exactly like QJSEngine (probed). This matches quickjs-ng 0.19's `JS_IsArray`, which also no longer punches through proxies.
* **Dead QObject wrappers:** after the wrapped C++ object is deleted, the JS wrapper survives and `isQObject()` stays `true` (QJSEngine parity: the classification does not branch on the pointer being alive), while `toQObject()` returns `nullptr`. For a QObject that lived in another thread the `destroyed` cleanup is delivered queued to the engine thread; a wrapper cached during that delivery window is re-validated by pointer identity on the next `newQObject()` of the same (possibly reused) address, so address reuse cannot serve a dead wrapper for a live object.
* **`console.count()` keying:** counters are keyed by the printed label (Node.js semantics), not by script and line number like V4 — quickjs-ng exposes no call-site information to C callbacks. The printed format (`label: N`) is identical. The label tables of `console.count()` / `console.time()` are capped at 1024 entries: a new label beyond the cap is counted/timed but not stored (the tables would otherwise grow without bound on dynamic labels, and that C++-side memory is invisible to `memoryUsage()`); the first overflow prints a one-shot warning, re-armed for each engine instance — a fresh engine created in the same process warns again when its own tables hit the cap.
* **`qsTr()` context:** the translation context is fixed (`"QQuickJSEngine"`); V4 derives it from the calling script's URL, which is not visible to C callbacks in quickjs-ng.
* **`exceptionStackTrace` frames:** parsed from the quickjs-ng `Error.stack` property into the V4 frame format `function:line:column:file`; native frames carry `-1/-1` and an empty file, like V4. A thrown non-Error value (e.g. `throw 'str'`) yields an empty list, since quickjs-ng attaches no stack to it. A nested `evaluate()` called from a C++ slot keeps the outer script frames in the inner error's stack, matching V4.
* **`isError()` for thrown primitives:** `isError()` is true for ANY thrown value — `throw 42` returns an error-flagged value holding 42 — while QJSEngine's `isError()` is true only for Error objects. This keeps C++ handling branch-free (everything reported by `evaluate()`/`call()` as an error IS one); `toString()` still returns the raw value. `errorType()` of such a value is `NoError`, exactly like QJSEngine: only real Error objects carry a class.
* **Engine-created errors:** `newErrorObject()` / `throwError()` build on the built-in prototypes, immune to scripts replacing `globalThis.TypeError` and friends (like V4). For `EvalError`/`URIError` the global constructor is still resolved: quickjs-ng 0.19 provides C helpers for the other five classes only. Messages containing an embedded NUL survive whole (the C `"%s"` constructors stop at the first NUL; the full payload is restored through a plain property write). The caller stacks printed by `console.trace()`/`console.assert()`/`console.exception()` are built the same way (`JS_NewError()`), so a replaced `globalThis.Error` cannot corrupt console output either.
* **`newSymbol()` description:** QuickJSEngine follows ECMA-262 (`Symbol('x').description === 'x'`); V4's `newSymbol()` leaves the description undefined even though `String()` still shows the name.
* **`errorType()` prototype walk:** the class is found by walking the prototype chain and comparing pointer identity with the built-in error prototypes captured in the engine constructor (before any script runs). Rewriting `e.name`, replacing the global constructors after the fact, or subclassing (`class MyRE extends RangeError`) cannot change the answer — a subclass reports its base class. Divergence: `Object.setPrototypeOf(err, RangeError.prototype)` reclassifies the value as `RangeError` here, while V4 keeps the class the object was constructed with. A Proxy trap met while walking the chain clears the pending exception and reports `GenericError`. The walk stops after 16 prototype hops (a guard against prototype cycles); V4 walks to the end, so a class wired deeper than 16 links reads as `GenericError` here.
* **`errorType()` of a Proxy:** a `Proxy` around an Error is not itself an Error object (the check is by class, like V4's internal class check), so `errorType()` reports `NoError` for it.
* **`call()` default `this`:** an omitted thisObject binds the engine global object, even for strict callees (QJSEngine parity). With an explicit primitive thisObject, the primitive follows regular JS call semantics (a sloppy callee boxes it, a strict one keeps it). `callWithInstance()` instead binds the global object for non-object instances, exactly like QJSEngine's method of the same name — the two APIs intentionally mirror their Qt counterparts.
* **Module re-registration:** `registerModule()` with the same name twice replaces the module for new imports; the previous internal module record stays alive until the engine is destroyed (quickjs-ng keeps module defs in a runtime-owned list with no public free API). Re-registering in a loop grows that unreachable list — avoid unbounded re-registration cycles.

</details>

**Additional API capabilities**

Since QuickJSEngine was created for console applications, it includes capabilities that QJSEngine does not have:

* `setExecutionTimeoutMs(ms)` — wall-clock execution time limit per script run. 0 disables it (the default). Protects against hangs and malicious scripts (DoS): an infinite loop or a catastrophic-backtracking regex is interrupted once the time runs out.
* `setStepBudget(steps)` — deterministic limit on executed engine steps per run. Unlike the timeout it does not depend on machine speed, which makes it test-friendly: a run that stays below the budget always completes, and a runaway loop is interrupted after at most the budget plus one poll interval. 0 disables it (the default).
* `setMemoryLimit(bytes)` — JS heap cap. The default is 64 MiB.
* `setMaxStackSize(bytes)` — JS recursion budget (stack guard). The default is 512 KiB plus a calibrated C-code allowance, clamped to the real bounds of the engine thread's stack; 0 disables the guard. The measured stack floor is cached per thread and not re-measured on stack switches: with coroutines or fibers, create the engine on the deepest stack it will ever run on.
* `setEvalCacheEnabled(bool)` — enables/disables the compiled-bytecode cache for repeated `evaluate()` calls with the same string (on by default).
* `setEvalCacheLimit(n)` — number of bytecode-cache entries kept (8 by default); worth limiting when `evaluate()` is called often with dynamically generated strings.
* `clearEvalCache()` — frees the bytecode cache immediately.
* `setAutoProcessPromises(bool)` — automatic processing of the microtask queue (`Promise`/`.then`) at the end of every top-level run — `evaluate()`, a C++-invoked call, a signal handler (on by default); when off, the queue is left to the host.
* `version()` — the quickjs-ng version string.
* `memoryUsage()` — detailed engine memory statistics (the `JSMemoryUsage` struct).
* `setGCThreshold(bytes)` — initial garbage-collector trigger threshold.
* `setDumpFlags(flags)` — debug engine flags: dumps of leaked atoms, objects and strings on engine destruction.
* `evaluate(script, fileName, lineNumber)` — starting line number, so JS errors land on the right lines in C++ logs.
* `translateJsError(message)` — translates engine error messages into Russian (details above, in the divergence list).
* BigInt — full support: conversion to `qint64`/`quint64` and back without precision loss for numbers above `2^53 - 1`.
* `QQuickJSValue::engine()` — returns the engine the value belongs to. Removed from QJSValue back in Qt 5 and absent in Qt 6, but I needed it in a multi-script object to determine which script a function was launched from.

## Project structure

* **01_example** — a simple example of using QuickJSEngine and QJSEngine.
* **02_speed** — a benchmark comparing the speed of QuickJSEngine and QJSEngine.
* **03_tests** — tests verifying that QuickJSEngine behavior matches QJSEngine. Built with ASan/UBSan/LSan by default; `lsan-suppressions.txt` next to `main.cpp` silences the not-ours libcrypto lazy-init allocations that Qt builds linking OpenSSL through Qt6Network (e.g. Gentoo) contribute at exit.
* **04_leakgate** — a long-run memory leak detector: it repeats the same workload in one engine many times and checks that memory consumption does not grow from cycle to cycle.
* **quickjs-ng** — the quickjs-ng core sources.
* **src** — the QuickJSEngine wrapper sources.

## AI tools

The entire wrapper was developed with AI models, because this task fits AI extremely well for the following reasons:
1. It is merely a wrapper around a ready-made existing JavaScript engine, not the engine itself.
2. The behavior of the wrapper with an alternative JavaScript engine can be compared against a reference existing engine, so discrepancies in behavior are found quickly.

Do not think that this wrapper was created with a simple "make me an analog of **QJSEngine**" prompt. In reality it was a rather long (~10 full days) multi-stage process of gradually building up functionality, regression testing, performance testing and tuning, code review, and so on, round and round many times. The code was written by the **GLM-5.2/5.3** model; code reviews were performed by **ChatGPT**, **Claude Sonnet**, **Qwen**, **Kimi**, **DeepSeek**, **GLM-5.2**. There were places in the code for which I made separate test programs to find out the real performance of different approaches. I also used the **Callgrind** tool to identify hot spots.

Even if you look down on AI code, at least take a look at the performance tests — there are some interesting moments to be seen there.

## License

The **QuickJSEngine** wrapper itself is distributed under the terms of [The Unlicense](https://unlicense.org/) (public domain dedication). You can use it in any projects without restrictions. The **quickjs-ng** core keeps its original MIT license.

---

## Performance tests

The benchmark suite (02_speed) is built around the embedding scenario: a C++ application running monitoring scripts, passing QObjects and QVariants across the bridge, re-evaluating scripts, creating and destroying engines. The weighted score therefore measures "host bridge + mixed scripting", not "faster JavaScript engine": in pure compute V4's JIT keeps the crown on several workloads (Object creation 1.41–2.15x, Regex 1.41–2.50x, Math loop 1.23–1.30x on Linux), while the interpreter takes others (Fibonacci 0.63–0.79x, function calls 0.56–0.94x, JSON.parse 0.55–0.80x, string operations 0.62–0.70x). The bridge is where QuickJSEngine wins: method calls from scripts (inline lookup 0.26–0.39x, hoisted 0.53–0.84x, a QObject wrapper as an argument 0.54–0.82x), method lookup on QObjects with many methods (hot 0.15–0.20x, overloaded dispatch 0.17–0.26x), and the bytecode cache makes a repeated `evaluate()` of the same string 34–44x faster (Eval warm 0.02–0.03x). The remaining weak spots are visible in the table: calls from C++ into JS (1.5–2.0x, the per-argument cost is 2–3x that of V4) and the conversion of a string list from JS to C++ (2.1–4.7x). Container rows come in pairs: through a `QVariant` parameter QJSEngine only wraps the JS object, so those `(wrap)` rows are informational (weight 0), while the `consume` rows pass a typed parameter and both engines convert — there the QVariantMap conversion is 0.88–0.93x and the QVariantList conversion 0.27–0.42x. Performance also depends on the processor: the JIT's advantage grows on fast cores with large caches, while the interpreter scales more uniformly — on the slow CPU (Intel i3-7100 in the table below) even the Math loop goes to the interpreter (0.95x). The weighted verdict is the same on all three machines: QuickJSEngine is 21–32% faster.

On Orange Pi Zero (not Zero 3) (ARMv7, 512 MB RAM) QJSEngine could not finish the test suite (measured on the earlier 24-case set): the OOM-killer terminates the process on the Promise test (the engine holds ~420 MB of memory that is not released until the engine is recreated). QuickJSEngine finished the whole suite with a peak consumption of 88 MB and zero memory retention after garbage collection.

```text
============================================================================================
AMD Ryzen 7 7700 8-Core Processor, 64-bit, Calculate Linux Desktop KDE, Qt 6.12.1
============================================================================================
Test                                      |     Qt V4 |   QuickJS | Ratio | Weight |  Winner
--------------------------------------------------------------------------------------------
Math loop                                 |   19.0 ns |   23.5 ns | 1.23x |     15 |   Qt V4
Function call overhead                    |   44.3 ns |   41.5 ns | 0.94x |      5 | QuickJS
Fibonacci (fib 30)                        | 110.04 ms |  87.39 ms | 0.79x |      5 | QuickJS
Object creation                           |   69.5 ns |   98.0 ns | 1.41x |     10 |   Qt V4
Array access                              |   77.6 ns |   64.6 ns | 0.83x |      5 | QuickJS
Regex (log-line match)                    |   1.06 us |   1.50 us | 1.41x |      5 |   Qt V4
JSON.parse (small)                        |   1.40 us |  908.8 ns | 0.65x |      5 | QuickJS
JSON.stringify (small)                    |   1.78 us |   1.80 us | 1.01x |      5 |   Qt V4
String ops (split+join)                   |   1.95 us |   1.21 us | 0.62x |      5 | QuickJS
C++ -> JS call                            |   27.0 ns |   53.5 ns | 1.98x |     15 |   Qt V4
C++ -> JS call (0 args)                   |   26.8 ns |   42.6 ns | 1.59x |      5 |   Qt V4
C++ -> JS call (1 arg)                    |   25.9 ns |   46.1 ns | 1.78x |      5 |   Qt V4
C++ -> JS call (5 args)                   |   34.1 ns |   75.7 ns | 2.22x |      5 |   Qt V4
C++ -> JS call (10 args)                  |   53.3 ns |  114.6 ns | 2.15x |      5 |   Qt V4
JS -> C++ method (hoisted)                |   83.9 ns |   70.6 ns | 0.84x |     15 | QuickJS
JS -> C++ method (inline)                 |  314.5 ns |   94.6 ns | 0.30x |     10 | QuickJS
JS -> C++ method (QObject* arg)           |   73.1 ns |   60.0 ns | 0.82x |      5 | QuickJS
Wrapper cache (newQObject)                |   18.0 ns |   17.5 ns | 0.97x |      5 | QuickJS
Identity (getChild)                       |   46.2 ns |   65.7 ns | 1.42x |      5 |   Qt V4
Signal emit, no listeners                 |    7.1 ns |    7.1 ns | 1.00x |      2 |   Qt V4
Signal emit, 1 JS callback                |   61.7 ns |   47.8 ns | 0.77x |      5 | QuickJS
Signal emit, 3 JS callbacks               |  173.3 ns |  125.6 ns | 0.72x |      5 | QuickJS
Promise microtasks                        |   2.30 us |   1.16 us | 0.51x |      5 | QuickJS
QVariant: String JS->C++                  |   92.4 ns |  100.2 ns | 1.08x |      5 |   Qt V4
QVariant: Map JS->C++ (wrap)              |  135.5 ns |  417.1 ns | 3.08x |      0 |   Qt V4
QVariant: Map JS->C++ consume             |  443.9 ns |  410.7 ns | 0.93x |      5 | QuickJS
QVariant: List JS->C++ (wrap)             |  179.5 ns |  281.6 ns | 1.57x |      0 |   Qt V4
QVariant: List JS->C++ consume            |  660.6 ns |  278.5 ns | 0.42x |      5 | QuickJS
QVariant: String C++->JS                  |  102.9 ns |   75.7 ns | 0.74x |      5 | QuickJS
QVariant: Map C++->JS                     |  616.9 ns |  313.1 ns | 0.51x |      5 | QuickJS
QVariant: List C++->JS                    |  442.2 ns |  126.6 ns | 0.29x |      5 | QuickJS
QVariant: List 32 C++ -> JS               |   1.46 us |  307.6 ns | 0.21x |      5 | QuickJS
QVariant: StringList 16 C++ -> JS (wrap)  |  293.1 ns |  288.7 ns | 0.99x |      0 | QuickJS
QVariant: StringList 16 C++ -> JS consume |   3.09 us |  824.7 ns | 0.27x |      5 | QuickJS
QVariant: StringList 16 JS->C++           |  297.8 ns |  627.8 ns | 2.11x |      5 |   Qt V4
Property cache                            |   56.7 ns |   56.5 ns | 1.00x |     10 | QuickJS
Property write (int)                      |   60.9 ns |   54.6 ns | 0.90x |      5 | QuickJS
C++ property read (int)                   |  103.4 ns |   63.2 ns | 0.61x |      0 | QuickJS
C++ property write (int)                  |  117.5 ns |   86.3 ns | 0.73x |      5 | QuickJS
Property write (UTF string)               |   82.7 ns |   77.3 ns | 0.94x |      5 | QuickJS
Negative cache                            |   45.9 ns |   42.1 ns | 0.92x |      5 | QuickJS
Eval warm (cache hit)                     |   6.70 us |  186.3 ns | 0.03x |      5 | QuickJS
Eval cold (compile)                       |   6.69 us |   2.39 us | 0.36x |      5 | QuickJS
Eval thrash (limit vs unique)             |   6.32 us |   6.04 us | 0.96x |      0 | QuickJS
Wrapper churn (create/delete)             |   2.40 us |   2.37 us | 0.99x |      5 | QuickJS
UTF property                              |  101.1 ns |   74.7 ns | 0.74x |      5 | QuickJS
Heavy object (property reads)             |   57.2 ns |   55.7 ns | 0.97x |     10 | QuickJS
Heavy object (method calls)               |   68.5 ns |   57.1 ns | 0.83x |     10 | QuickJS
QObject hot lookup (40 names)             |  428.9 ns |   84.9 ns | 0.20x |      5 | QuickJS
QObject overloaded dispatch (3 overloads) |   1.59 us |  294.2 ns | 0.18x |      5 | QuickJS
QObject cold lookup (40 methods)          |  21.91 us |   9.28 us | 0.42x |      0 | QuickJS
Engine ctor+dtor                          | 440.15 us |  78.39 us | 0.18x |      0 | QuickJS
--------------------------------------------------------------------------------------------
Relative score (out of 277):
  QJSEngine (Qt V4) : 125.39
  QQuickJSEngine    : 151.61
  (relative score requires both engines; single-engine run)
  (7 weight-0 row(s): informational, excluded from both aggregates)
  Winner: QQuickJSEngine (20.91% faster)

Throughput index (geometric mean of ops/sec, higher = faster):
  QJSEngine (Qt V4) : 3970366.19
  QQuickJSEngine    : 5412749.50

============================================================================================
NanoPi R3S, RK3566, arm64, 64-bit, Buildroot 2026.11, Qt 6.11.3
============================================================================================
Test                                      |     Qt V4 |   QuickJS | Ratio | Weight |  Winner
--------------------------------------------------------------------------------------------
Math loop                                 |  299.1 ns |  387.3 ns | 1.30x |     15 |   Qt V4
Function call overhead                    |  997.9 ns |  646.5 ns | 0.65x |      5 | QuickJS
Fibonacci (fib 30)                        |    1.97 s |    1.41 s | 0.71x |      5 | QuickJS
Object creation                           |  978.5 ns |   2.04 us | 2.09x |     10 |   Qt V4
Array access                              |   1.28 us |   1.16 us | 0.91x |      5 | QuickJS
Regex (log-line match)                    |  15.82 us |  27.88 us | 1.76x |      5 |   Qt V4
JSON.parse (small)                        |  41.81 us |  22.82 us | 0.55x |      5 | QuickJS
JSON.stringify (small)                    |  55.58 us |  47.67 us | 0.86x |      5 | QuickJS
String ops (split+join)                   |  48.04 us |  31.09 us | 0.65x |      5 | QuickJS
C++ -> JS call                            |  743.8 ns |   1.16 us | 1.55x |     15 |   Qt V4
C++ -> JS call (0 args)                   |  681.1 ns |  919.5 ns | 1.35x |      5 |   Qt V4
C++ -> JS call (1 arg)                    |  721.0 ns |   1.04 us | 1.44x |      5 |   Qt V4
C++ -> JS call (5 args)                   |  873.7 ns |   1.50 us | 1.72x |      5 |   Qt V4
C++ -> JS call (10 args)                  |   1.05 us |   2.08 us | 1.99x |      5 |   Qt V4
JS -> C++ method (hoisted)                |   2.18 us |   1.42 us | 0.65x |     15 | QuickJS
JS -> C++ method (inline)                 |   8.42 us |   2.17 us | 0.26x |     10 | QuickJS
JS -> C++ method (QObject* arg)           |   1.92 us |   1.27 us | 0.66x |      5 | QuickJS
Wrapper cache (newQObject)                |  410.9 ns |  378.8 ns | 0.92x |      5 | QuickJS
Identity (getChild)                       |   1.15 us |   1.22 us | 1.05x |      5 |   Qt V4
Signal emit, no listeners                 |  134.1 ns |  133.2 ns | 0.99x |      2 | QuickJS
Signal emit, 1 JS callback                |   1.70 us |   1.29 us | 0.76x |      5 | QuickJS
Signal emit, 3 JS callbacks               |   4.38 us |   3.40 us | 0.78x |      5 | QuickJS
Promise microtasks                        |  28.47 us |  23.15 us | 0.81x |      5 | QuickJS
QVariant: String JS->C++                  |   2.74 us |   2.36 us | 0.86x |      5 | QuickJS
QVariant: Map JS->C++ (wrap)              |   3.39 us |  10.50 us | 3.10x |      0 |   Qt V4
QVariant: Map JS->C++ consume             |  12.55 us |  11.07 us | 0.88x |      5 | QuickJS
QVariant: List JS->C++ (wrap)             |   5.03 us |   4.75 us | 0.94x |      0 | QuickJS
QVariant: List JS->C++ consume            |  18.56 us |   5.08 us | 0.27x |      5 | QuickJS
QVariant: String C++->JS                  |   2.03 us |   1.55 us | 0.77x |      5 | QuickJS
QVariant: Map C++->JS                     |  15.70 us |   8.59 us | 0.55x |      5 | QuickJS
QVariant: List C++->JS                    |   8.82 us |   3.28 us | 0.37x |      5 | QuickJS
QVariant: List 32 C++ -> JS               |  28.16 us |   7.11 us | 0.25x |      5 | QuickJS
QVariant: StringList 16 C++ -> JS (wrap)  |   6.91 us |   6.71 us | 0.97x |      0 | QuickJS
QVariant: StringList 16 C++ -> JS consume |  69.81 us |  16.21 us | 0.23x |      5 | QuickJS
QVariant: StringList 16 JS->C++           |   9.62 us |  19.80 us | 2.06x |      5 |   Qt V4
Property cache                            |   1.61 us |   1.28 us | 0.80x |     10 | QuickJS
Property write (int)                      |   1.77 us |   1.17 us | 0.66x |      5 | QuickJS
C++ property read (int)                   |   2.48 us |   1.67 us | 0.67x |      0 | QuickJS
C++ property write (int)                  |   2.75 us |   2.32 us | 0.84x |      5 | QuickJS
Property write (UTF string)               |   2.46 us |   2.07 us | 0.84x |      5 | QuickJS
Negative cache                            |   1.38 us |  926.8 ns | 0.67x |      5 | QuickJS
Eval warm (cache hit)                     | 237.70 us |   5.25 us | 0.02x |      5 | QuickJS
Eval cold (compile)                       | 236.89 us |  77.09 us | 0.33x |      5 | QuickJS
Eval thrash (limit vs unique)             | 223.54 us | 156.96 us | 0.70x |      0 | QuickJS
Wrapper churn (create/delete)             |  44.82 us |  49.11 us | 1.10x |      5 |   Qt V4
UTF property                              |   3.04 us |   1.61 us | 0.53x |      5 | QuickJS
Heavy object (property reads)             |   1.70 us |   1.22 us | 0.72x |     10 | QuickJS
Heavy object (method calls)               |   1.89 us |   1.23 us | 0.65x |     10 | QuickJS
QObject hot lookup (40 names)             |  12.06 us |   1.83 us | 0.15x |      5 | QuickJS
QObject overloaded dispatch (3 overloads) |  41.63 us |   7.27 us | 0.17x |      5 | QuickJS
QObject cold lookup (40 methods)          | 661.99 us | 279.54 us | 0.42x |      0 | QuickJS
Engine ctor+dtor                          |   6.91 ms |   1.75 ms | 0.25x |      0 | QuickJS
--------------------------------------------------------------------------------------------
Relative score (out of 277):
  QJSEngine (Qt V4) : 119.37
  QQuickJSEngine    : 157.63
  (relative score requires both engines; single-engine run)
  (7 weight-0 row(s): informational, excluded from both aggregates)
  Winner: QQuickJSEngine (32.06% faster)

Throughput index (geometric mean of ops/sec, higher = faster):
  QJSEngine (Qt V4) : 163776.72
  QQuickJSEngine    : 243936.20

============================================================================================
Intel(R) Core(TM) i3-7100 CPU @ 3.90GHz, 64-bit, Windows 10 Version 22H2, Qt 6.11.2
============================================================================================
Test                                      |     Qt V4 |   QuickJS | Ratio | Weight |  Winner
--------------------------------------------------------------------------------------------
Math loop                                 |   35.5 ns |   33.7 ns | 0.95x |     15 | QuickJS
Function call overhead                    |  103.8 ns |   58.0 ns | 0.56x |      5 | QuickJS
Fibonacci (fib 30)                        | 209.21 ms | 130.82 ms | 0.63x |      5 | QuickJS
Object creation                           |   71.9 ns |  154.4 ns | 2.15x |     10 |   Qt V4
Array access                              |  116.2 ns |  115.5 ns | 0.99x |      5 | QuickJS
Regex (log-line match)                    |   1.16 us |   2.90 us | 2.50x |      5 |   Qt V4
JSON.parse (small)                        |   2.69 us |   2.15 us | 0.80x |      5 | QuickJS
JSON.stringify (small)                    |   4.06 us |   2.82 us | 0.69x |      5 | QuickJS
String ops (split+join)                   |   3.29 us |   2.30 us | 0.70x |      5 | QuickJS
C++ -> JS call                            |   63.7 ns |   93.8 ns | 1.47x |     15 |   Qt V4
C++ -> JS call (0 args)                   |   53.0 ns |   75.1 ns | 1.42x |      5 |   Qt V4
C++ -> JS call (1 arg)                    |   54.4 ns |   82.6 ns | 1.52x |      5 |   Qt V4
C++ -> JS call (5 args)                   |   83.3 ns |  128.3 ns | 1.54x |      5 |   Qt V4
C++ -> JS call (10 args)                  |  109.4 ns |  184.3 ns | 1.68x |      5 |   Qt V4
JS -> C++ method (hoisted)                |  198.2 ns |  104.7 ns | 0.53x |     15 | QuickJS
JS -> C++ method (inline)                 |  450.2 ns |  174.2 ns | 0.39x |     10 | QuickJS
Wrapper cache (newQObject)                |   31.4 ns |   33.6 ns | 1.07x |      5 |   Qt V4
Identity (getChild)                       |   96.0 ns |   98.2 ns | 1.02x |      5 |   Qt V4
JS -> C++ method (QObject* arg)           |  168.3 ns |   90.4 ns | 0.54x |      5 | QuickJS
Signal emit, no listeners                 |   12.4 ns |   13.0 ns | 1.04x |      2 |   Qt V4
Signal emit, 1 JS callback                |  112.1 ns |   96.7 ns | 0.86x |      5 | QuickJS
Signal emit, 3 JS callbacks               |  303.5 ns |  242.8 ns | 0.80x |      5 | QuickJS
Promise microtasks                        |   2.11 us |   1.50 us | 0.71x |      5 | QuickJS
QVariant: String JS->C++                  |  200.0 ns |  223.8 ns | 1.12x |      5 |   Qt V4
QVariant: Map JS->C++                     |  312.6 ns |  931.3 ns | 2.98x |      5 |   Qt V4
QVariant: List JS->C++                    |  379.5 ns |  466.0 ns | 1.23x |      5 |   Qt V4
QVariant: String C++->JS                  |  140.3 ns |  113.6 ns | 0.81x |      5 | QuickJS
QVariant: Map C++->JS                     |   1.03 us |  546.2 ns | 0.53x |      5 | QuickJS
QVariant: List C++->JS                    |  519.8 ns |  410.9 ns | 0.79x |      5 | QuickJS
QVariant: List 32 C++ -> JS               |   2.41 us |   1.26 us | 0.52x |      5 | QuickJS
QVariant: StringList 16 C++ -> JS (wrap)  |  379.0 ns |  585.2 ns | 1.54x |      0 |   Qt V4
QVariant: StringList 16 C++ -> JS consume |   4.09 us |   1.70 us | 0.42x |      5 | QuickJS
QVariant: StringList 16 JS->C++           |  689.4 ns |   3.27 us | 4.74x |      5 |   Qt V4
Property cache                            |  145.7 ns |  107.2 ns | 0.74x |     10 | QuickJS
Property write (int)                      |  136.1 ns |   83.5 ns | 0.61x |      5 | QuickJS
C++ property read (int)                   |  168.2 ns |  121.6 ns | 0.72x |      0 | QuickJS
C++ property write (int)                  |  181.6 ns |  149.1 ns | 0.82x |      5 | QuickJS
Property write (UTF string)               |  177.0 ns |  197.4 ns | 1.12x |      5 |   Qt V4
Negative cache                            |  103.4 ns |   73.9 ns | 0.71x |      5 | QuickJS
Eval warm (cache hit)                     |  13.31 us |  343.0 ns | 0.03x |      5 | QuickJS
Eval cold (compile)                       |  13.31 us |   4.47 us | 0.34x |      5 | QuickJS
Eval thrash (limit vs unique)             |  12.82 us |   9.83 us | 0.77x |      0 | QuickJS
Wrapper churn (create/delete)             |   3.54 us |   4.56 us | 1.29x |      5 |   Qt V4
UTF property                              |  205.4 ns |  129.2 ns | 0.63x |      5 | QuickJS
Heavy object (property reads)             |  146.1 ns |  106.1 ns | 0.73x |     10 | QuickJS
Heavy object (method calls)               |  170.3 ns |  100.1 ns | 0.59x |     10 | QuickJS
QObject hot lookup (40 names)             |  757.7 ns |  149.5 ns | 0.20x |      5 | QuickJS
QObject overloaded dispatch (3 overloads) |   2.29 us |  601.2 ns | 0.26x |      5 | QuickJS
QObject cold lookup (40 methods)          |  43.58 us |  24.56 us | 0.56x |      0 | QuickJS
Engine ctor+dtor                          | 445.24 us | 147.72 us | 0.33x |      0 | QuickJS
--------------------------------------------------------------------------------------------
Relative score (out of 277):
  QJSEngine (Qt V4) : 125.39
  QQuickJSEngine    : 151.61
  (relative score requires both engines; single-engine run)
  (5 weight-0 row(s): informational, excluded from both aggregates)
  Winner: QQuickJSEngine (20.90% faster)

Throughput index (geometric mean of ops/sec, higher = faster):
  QJSEngine (Qt V4) : 2278372.24
  QQuickJSEngine    : 2889466.69
```
