# NovaC

Interpreted language engine in C++20. Custom syntax, bit-exact types, and memory currently being integrated.

## Getting Started

```sh
make -j4
./bin/novac examples/legacy.nc
make -j4 test
```

The legacy example outputs `42` followed by `120`. The current CLI assembles Atomic and Essentials, validates the AST, and interprets it. It still uses `func`, `let`, and legacy dynamic values. It does not claim to implement the new typed syntax. The exit code indicates interpretation success or failure.

## Architecture

- `engine`: sources, lexer, parser, AST, symbols, diagnostics, and execution.
- `assets/atomic`: expressions and literals.
- `assets/essentials`: variables, blocks, functions, and control flow.
- `assets/types`: definitions, binary values, and layout.
- `assets/memory`: address spaces, allocations, and references.
- `app`: demo executable.

The type model and memory are not yet integrated with the legacy language's variables. The next milestone is unifying typed values and storage locations.

**[Detailed Design](docs/CONCEPTION.md)** — proposed contracts, target syntax, component analysis, and implementation plan.
