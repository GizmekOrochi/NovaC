# NovaC

Interpreted language engine in C++20. Custom syntax, bit-exact types, and memory currently being integrated.

## Getting Started

```sh
make
./bin/novac examples/exemple.nc
make test
```

All demonstration language definitions and callbacks are in `app/main.cpp`.
The `examples/` directory contains only `exemple.nc`, the input program for
an AST-free interpreter with variables, assignments, arithmetic, conditions,
blocks and loops. The program is parsed completely before execution and the
final variable values are displayed (`total = 42`, `x = 5`). This is a demo,
not the future NovaC Standard grammar.

The historical Atomic, Essentials, Types and Memory demonstration is retained
in the same `app/main.cpp`. Its original input is a regression fixture:

```sh
make legacy-demo
```

## Architecture

- `engine`: sources, lexer, parser, AST, symbols, diagnostics, and execution.
- `assets/atomic`: expressions and literals.
- `assets/essentials`: variables, blocks, functions, and control flow.
- `assets/types`: definitions, binary values, and layout.
- `assets/memory`: address spaces, allocations, and references.
- `app`: demo executable.

The type model and memory are not yet integrated with the legacy language's
variables. The next milestone is unifying typed values and storage locations in
NovaC Standard.

## Generic syntax API (C++20)

The existing lexer and Pratt parser now accept generic token categories and owned
semantic values. No AST or runtime is needed unless the language elects to use
one. Legacy clients keep their default profile and original AST entry points.

```cpp
#include "NovaC.hpp"
using namespace novac;
lexer::LexerRegistry lex{registry::DuplicatePolicy::Error,
    lexer::LexerDefaults::Empty, lexer::SelectionPolicy::LongestMatch};
lex.regex("integer", ids::TokenKind{"Numbers::INTEGER"}, "[0-9]+");
lex.literal("plus", ids::TokenKind{"Ops::ADD"}, "+");
lex.skipRegex("spaces", "[ \\t\\n]+");
parser::ParserRegistry reg;
reg.declareDomain<int>("expression");
reg.valuePrefix("expression", ids::TokenKind{"Numbers::INTEGER"},
    [](parser::ParserContext& c) -> parser::ParseResult {
        return std::stoi(c.advance().text);
    });
reg.valueInfix("expression", ids::TokenKind{"Ops::ADD"}, 10,
    parser::Associativity::Left,
    [](auto&, auto a, const auto&, auto b) -> parser::SemanticValue {
        return std::any_cast<int>(a) + std::any_cast<int>(b);
    });
int result = parser::Parser{reg, "expression"}.parseAs<int>(
    lexer::Lexer{lex}.tokenize("20 + 22")); // 42
```

Run all five generic demonstrations (including the declarative calculator,
progressive feature installation, and a closure-based interpreter with variables,
assignment, blocks, conditions and loops):

```sh
make generic-demo
```

This runs `bin/novac --generic-demo examples/exemple.nc`; there is no separate C++ demo executable.

See [Generic syntax reference](docs/GENERIC_SYNTAX.md) for rule registration,
regex dialect, modes, semantic values, productions and feature composition.
See [CHANGELOG](CHANGELOG.md) and [delivery report](DELIVERY_REPORT.md) for the
verified scope, results and remaining acceptance gaps. The NovaC Standard host
syntax is not implemented by this C++ engine change.

## Stabilization checks

```sh
make clean
make -j4 all
make -j4 test
./bin/novac examples/exemple.nc
make generic-demo
make legacy-demo
```

Successive `installFeatures` calls reuse installed matching dependency revisions
and recompile the merged declarative grammar. Structured installations own their
input definitions and reject invalid default entries or non-emitting lexical
categories referenced by the grammar. See the generic syntax reference for
identity, mutation, action and dispatch contracts. The benchmark is available
as `make lexer-benchmark`; for optimized measurements, rebuild with `-O2`.
The delivery report records the actual baseline, test and sanitizer outcomes.
