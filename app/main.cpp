// NovaC API showcase -- C++20, no changes to engine or assets.
// This is a demonstration language, not the future NovaC Standard grammar.
#include <NovaC.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace a = novac::assets::atomic;
namespace e = novac::assets::essentials;
namespace t = novac::assets::types;
namespace m = novac::assets::memory;
namespace ast = novac::ast;
namespace rt = novac::runtime;
namespace p = novac::parser;
namespace src = novac::source;

using Engine = novac::controllers::EngineController;
using Value = rt::Value;

// Metadata is descriptive: the operator below still implements saturation.
struct DisplayUnit {
    std::string name;
};

// A real new operation, not just another spelling for addition.
// Atomic installs its token, Pratt rule, AST carrier and runtime dispatcher.
class SaturatingAdd final : public a::operations::NumericBinaryOperationAtomic {
public:
    SaturatingAdd()
        : NumericBinaryOperationAtomic(
            "demo.satadd",
            "Saturating addition on unsigned 8-bit values",
            a::TokenPattern::text("+|"),
            10
        ) {}

private:
    Evaluator makeEvaluator() const override {
        return [](const Value& lhs, const Value& rhs) {
            const int x{lhs.asInt()};
            const int y{rhs.asInt()};

            if(x < 0 || x > 255 || y < 0 || y > 255)
                throw std::runtime_error("+| expects two u8 values (0..255)");

            return Value::integer(std::min(255, x + y));
        };
    }
};

// A genuinely new lexical form: 0b1010. The recognizer produces a tagged token.
// The corresponding literal feature creates and evaluates its own AST node.
class BinaryLiteral final : public a::LiteralFeature {
public:
    a::LiteralInfo info() const override {
        return {
            .id = "demo.binary",
            .description = "Binary literal",
            .nodeKind = "BinaryLiteral",
            .pattern = a::TokenPattern::key("$binary"),
            .capabilities = {"demo.literal.binary"}
        };
    }

    void install(a::AtomicController& atomic) const override {
        auto& engine{atomic.engine()};

        // Recognize a binary literal before the standard integer rule.
        engine.lexer().tokenRule("demo.binary", 100, [](std::string_view text) -> std::optional<novac::lexer::TokenRuleMatch> {
            if(!text.starts_with("0b"))
                return std::nullopt;

            std::size_t n{2};
            int value{0};

            while (n < text.size() && (text[n] == '0' || text[n] == '1')) {
                const int bit{text[n++] - '0'};
                if(value > (std::numeric_limits<int>::max() - bit) / 2)
                    throw std::runtime_error("Binary literal overflow");
                value = value * 2 + bit;
            }

            const bool invalidSuffix{
                n < text.size() && (
                    (text[n] >= '0' && text[n] <= '9') ||
                    (text[n] >= 'a' && text[n] <= 'z') ||
                    (text[n] >= 'A' && text[n] <= 'Z') ||
                    text[n] == '_'
                )
            };

            if(n == 2 || invalidSuffix)
                throw std::runtime_error("Invalid binary literal");

            return novac::lexer::TokenRuleMatch{
                n,
                novac::token::Kind::Integer,
                std::string(text.substr(0, n)),
                {},
                "$binary"
            };
        });

        // Describe the AST node produced by the parser.
        engine.node({
            "BinaryLiteral",
            {{"value", ast::FieldKind::Int, true}},
            {novac::assets::traits::Expression, novac::assets::traits::Literal},
            "Custom binary literal"
        });

        // Convert the tagged token into an AST node.
        engine.prefix(atomic.expressionDomain(), "$binary", [](p::ParserContext& ctx) {
            const auto token{ctx.consumeKind(novac::token::Kind::Integer)};
            auto node{ast::Node::make("BinaryLiteral")};
            node->set("value", std::stoi(token.text.substr(2), nullptr, 2));
            return node;
        });

        // Evaluate the AST node as an ordinary runtime integer.
        engine.expression("BinaryLiteral", [](const ast::Node& node, rt::RuntimeContext&) {
            return Value::integer(node.integer("value"));
        });
    }
};

// A custom storage capability changes how a type is physically encoded.
// The logical value is unchanged. This is bit inversion, not encryption.
class InvertedStorage final : public t::StorageCapability {
    static t::BitValue invert(t::BitValue value) {
        for(std::size_t i{}; i < value.bitSize(); ++i)
            value.setBit(i, !value.bit(i));
        return value;
    }

public:
    t::BitValue load(const t::StorageContext& ctx, const t::TypeDefinition&, const t::BitStorage& storage, t::BitAddress addr) const override {
        return invert(ctx.loadBits(storage, addr, 8));
    }

    void store(const t::StorageContext& ctx, const t::TypeDefinition&, t::BitStorage& storage, t::BitAddress addr, const t::BitValue& value) const override {
        ctx.storeBits(storage, addr, invert(value));
    }
};

// Memory operations are open-ended: introduce a new command without editing MemoryController.
struct CopyBits {
    struct Request {
        m::Address from;
        m::Address to;
        std::size_t width;
    };

    using Result = void;
};

class CopyBitsHandler final : public m::MemoryOperationHandler<CopyBits> {
public:
    void execute(m::MemoryContext& ctx, const Request& req) const override {
        const auto bits{static_cast<const m::MemoryContext&>(ctx)
            .access(req.from.space)
            .loadBits(req.from.bitOffset, req.width)};

        ctx.access(req.to.space).storeBits(req.to.bitOffset, bits);
    }
};


// Host-side type/memory bridge. 
// Runtime Value has no TypeId or MemoryReference alternative yet, so the script receives integer handles by convention.
// These are not C++ pointers; validation and provenance stay in this object.
class Machine {
    t::TypeController types_;
    t::LayoutController layouts_{types_};
    t::StorageController storage_{types_, layouts_};
    m::MemoryController memory_{types_, layouts_, storage_};
    m::AddressSpaceId ram_;
    m::RegionId region_;
    std::map<int, m::MemoryReference> slots_;
    int next_{1};

    const m::MemoryReference& ref(int id) const {
        if(!slots_.contains(id))
            throw std::runtime_error("Unknown memory handle");
        return slots_.at(id);
    }

    int checkedWidth(const t::TypeId& type) const {
        return static_cast<int>(layouts_.compute(type).bitSize);
    }

    t::BitValue bitsFor(const t::TypeId& type, int value) const {
        const int width{checkedWidth(type)};
        if(width <= 0 || width > 16 || value < 0 || static_cast<unsigned>(value) >= (1u << width))
            throw std::runtime_error("Value does not fit the demo memory type");
        return t::BitValue::fromUnsigned(static_cast<unsigned>(value), width);
    }

public:
    Machine() {
        // Primitive descriptors, an alias, a struct and custom storage.
        types_.definePrimitive("u2")
            .bits(2)
            .alignmentBits(1)
            .unsignedType()
            .commit();

        types_.definePrimitive("u8")
            .bits(8)
            .alignmentBits(1)
            .unsignedType()
            .representation<t::IntegerRepresentation>()
            .extension<t::ArithmeticProperties>(t::ArithmeticProperties{t::OverflowBehavior::Saturate})
            .extension<DisplayUnit>(DisplayUnit{"octet"})
            .commit();

        types_.definePrimitive("i32")
            .bits(32)
            .signedType()
            .representation<t::IntegerRepresentation>()
            .commit();

        types_.definePrimitive("f32")
            .bits(32)
            .signless()
            .representation<t::FloatingPointRepresentation>(8, 23)
            .commit();

        types_.definePrimitive("inverted8")
            .bits(8)
            .alignmentBits(1)
            .unsignedType()
            .capability<t::StorageCapability, InvertedStorage>()
            .commit();

        types_.registerAlias("octet", t::TypeId{"u8"});

        t::aggregate::defineStruct(types_, "Packet")
            .field("kind", t::TypeId{"u2"})
            .field("payload", t::TypeId{"u8"})
            .commit();

        // Type resolution is a separate service: registering a signature does not automatically turn the legacy dynamic expression evaluator into a typed one.
        a::literals::IntegerLiteralAtomic integer;
        a::operations::AddOperationAtomic add;
        SaturatingAdd sat;
        types_.bindLiteral(integer, t::TypeId{"i32"});
        types_.registerOperation(add, {t::TypeId{"i32"}, t::TypeId{"i32"}}, t::TypeId{"i32"});
        types_.registerOperation(sat, {t::TypeId{"u8"}, t::TypeId{"u8"}}, t::TypeId{"u8"});
        types_.registerConversion(t::TypeId{"u2"}, t::TypeId{"u8"}, t::ConversionKind::Explicit);
        types_.finalize(); // Freeze the descriptor set; no implicit promotions installed.

        ram_ = memory_.createAddressSpace("ram", 256, std::make_unique<m::BitStorageAccess>(256));
        region_ = memory_.createRegion("heap", {m::Address{ram_, 0}, 256});
        memory_.capabilities().emplace<m::MemoryOperationHandler<CopyBits>, CopyBitsHandler>();
    }

    void describe() {
        const auto packet{layouts_.compute(t::TypeId{"Packet"})};
        const auto u2{layouts_.compute(t::TypeId{"u2"})};

        std::cout << "[types] u2=" << u2.bitSize << " bits; Packet=" << packet.bitSize << " bits\n";
        for(const auto& member : packet.components)
            std::cout << "[layout] field " << member.componentIndex << " at bit " << member.bitOffset << ", width " << member.bitSize << '\n';

        SaturatingAdd sat;
        const std::array operands{t::TypeId{"u8"}, t::TypeId{"u8"}};
        const auto resolved{types_.resolveOperationDetailed(sat, operands)};
        if(!resolved.ok())
            throw std::runtime_error("Custom operator resolution failed");

        std::cout << "[types] u8 +| u8 -> " << resolved.resolution->result.name << '\n';
        const std::array mixed{t::TypeId{"u2"}, t::TypeId{"u8"}};
        std::cout << "[types] u2 +| u8 resolves: " << std::boolalpha << types_.resolveOperationDetailed(sat, mixed).ok() << '\n';

        auto literal{ast::Node::make("IntegerLiteral")};
        a::literals::IntegerLiteralAtomic feature;
        const auto literalType{types_.resolveLiteral(feature, *literal)};
        if(!literalType)
            throw std::runtime_error("Missing literal type binding");
        std::cout << "[types] integer literal -> " << literalType->name << '\n';

        // Build an aggregate from its actual layout and store it as a typed value.
        const auto packetRef{memory_.allocate(region_, t::TypeId{"Packet"})};
        t::BitValue packetBits{packet.bitSize};
        packetBits.insert(packet.components.at(0).bitOffset, t::BitValue::fromUnsigned(3, 2));
        packetBits.insert(packet.components.at(1).bitOffset, t::BitValue::fromUnsigned(42, 8));
        memory_.store(packetRef, packetBits);
        const auto loaded{memory_.load(packetRef)};

        if(loaded.extract(packet.components.at(0).bitOffset, 2).toUnsigned() != 3 || loaded.extract(packet.components.at(1).bitOffset, 8).toUnsigned() != 42)
            throw std::runtime_error("Aggregate storage check failed");

        std::cout << "[aggregate] Packet {kind=3, payload=42}, packed=" << loaded.toUnsigned() << '\n';
        memory_.release(*packetRef.provenance);

        // A dead lifetime invalidates managed accesses but does not erase raw bits.
        const auto lifetime{memory_.beginLifetime()};
        const auto local{memory_.allocate(region_, t::TypeId{"u2"}, lifetime)};
        memory_.store(local, t::BitValue::fromUnsigned(3, 2));
        memory_.endLifetime(lifetime);
        bool rejected{false};

        try {
            (void)memory_.load(local);
        } catch (const m::MemoryError& err) {
            rejected = err.code() == m::MemoryErrorCode::DeadLifetime;
        }

        if(!rejected || memory_.loadBits(local.address, 2).toUnsigned() != 3)
            throw std::runtime_error("Lifetime check failed");
        memory_.release(*local.provenance);
        std::cout << "[lifetime] dead managed reference rejected; raw bits preserved\n";
    }

    // Pack a struct through its real layout; the result is its physical bits.
    int packPacket(int kind, int payload) {
        const t::TypeId type{"Packet"};
        const auto layout{layouts_.compute(type)};
        t::BitValue data{layout.bitSize};
        data.insert(layout.components.at(0).bitOffset, bitsFor(t::TypeId{"u2"}, kind));
        data.insert(layout.components.at(1).bitOffset, bitsFor(t::TypeId{"u8"}, payload));
        const auto cell{memory_.allocate(region_, type)};

        try {
            memory_.store(cell, data);
            const auto result{memory_.load(cell).toUnsigned()};
            memory_.release(*cell.provenance);
            return static_cast<int>(result);
        } catch (...) {
            memory_.release(*cell.provenance);
            throw;
        }
    }

    int alloc(std::string type, int value) {
        const t::TypeId id{std::move(type)};
        auto bits{bitsFor(id, value)}; // Check before allocating.
        const auto r{memory_.allocate(region_, id)};

        try {
            memory_.store(r, bits);
            if(next_ == std::numeric_limits<int>::max())
                throw std::runtime_error("Handle exhaustion");
            const int handle{next_++};
            slots_.emplace(handle, r);
            return handle;
        } catch (...) {
            memory_.release(*r.provenance);
            throw;
        }
    }

    int read(int id) const {
        return static_cast<int>(memory_.load(ref(id)).toUnsigned());
    }

    void write(int id, int value) {
        const auto& reference{ref(id)};
        memory_.store(reference, bitsFor(reference.type, value));
    }

    int address(int id) const {
        return static_cast<int>(ref(id).address.bitOffset);
    }

    int raw(int id) const {
        const auto& r{ref(id)};
        memory_.validateReference(r);
        return static_cast<int>(memory_.loadBits(r.address, checkedWidth(r.type)).toUnsigned());
    }

    void copyRaw(int from, int to) {
        const auto& a{ref(from)};
        const auto& b{ref(to)};
        memory_.validateReference(a);
        memory_.validateReference(b);
        const int width{checkedWidth(a.type)};
        if(width != checkedWidth(b.type))
            throw std::runtime_error("Copy width mismatch");
        memory_.invoke<CopyBits>(ram_, {a.address, b.address, static_cast<std::size_t>(width)});
    }

    void release(int id) {
        // Keep the old reference so a subsequent load exercises provenance checks.
        memory_.release(*ref(id).provenance);
    }

    bool alive(int id) const {
        return memory_.allocationActive(*ref(id).provenance);
    }

    int addCells(int lhs, int rhs) {
        // Explicitly connect the type resolver to a runtime operation on real memory references.
        // An explicit u2 -> u8 conversion is not enough to make the mixed-width operation legal.
        const auto& left{ref(lhs)};
        const auto& right{ref(rhs)};

        const std::array operands{left.type, right.type};
        const auto resolved{types_.resolveOperationDetailed(SaturatingAdd{}, operands)};
        if(!resolved.ok())
            throw std::runtime_error("No typed +| overload for these memory cells");
        return alloc(resolved.resolution->result.name, std::min(255, read(lhs) + read(rhs)));
    }

    int bit(int id, int index) const {
        const auto bits{memory_.load(ref(id))};
        if(index < 0 || static_cast<std::size_t>(index) >= bits.bitSize())
            throw std::runtime_error("Bit index out of bounds");
        return bits.bit(static_cast<std::size_t>(index)) ? 1 : 0;
    }

    void setBit(int id, int index, int value) {
        const auto& r{ref(id)};
        auto bits{memory_.load(r)};
        if(index < 0 || static_cast<std::size_t>(index) >= bits.bitSize() || (value != 0 && value != 1))
            throw std::runtime_error("Invalid bit assignment");
        bits.setBit(static_cast<std::size_t>(index), value != 0);
        memory_.store(r, bits);
    }
};

// Reuse the existing FunctionDeclaration and ReturnStatement nodes, but replace
// the surface grammar with: recipe name [a -> b] yields expression;
// Program's declaration pre-pass will register this just like an ordinary func.
void installRecipe(Engine& engine, const e::EssentialsController& essentials) {
    const auto core{essentials.core()};
    const auto fn{essentials.functions()};

    engine.keyword("recipe");
    engine.keyword("yields");
    engine.ensureSymbol("[");
    engine.ensureSymbol("]");
    engine.ensureSymbol("->");

    engine.parseRule(core.statementDomain, "recipe", [core, fn](p::ParserContext& ctx) {
        ctx.consume("recipe");

        const auto name{e::helpers::consumeIdentifier(ctx, "recipe name")};
        const auto names{e::helpers::parseIdentifierList(ctx, "[", "]", "->")};

        ctx.consume("yields");
        auto expr{ctx.parse(core.expressionDomain)};
        ctx.consume(core.semicolonToken);

        ast::NodeList params;
        for(const auto& n : names) {
            auto param{ast::Node::make(fn.parameterNodeKind)};
            param->set(fn.nameField, n);
            params.push_back(param);
        }

        auto ret{ast::Node::make(fn.returnNodeKind)};
        ret->set(fn.valueField, expr);
        auto decl{ast::Node::make(fn.declarationNodeKind)};

        decl->set(fn.nameField, name);
        decl->set(fn.parametersField, std::move(params));
        decl->set(fn.bodyField, ret);

        return decl;
    });
}

// A new statement with its own AST schema AND runtime handler.
// Unlike recipe, this one does not lower to an existing Essentials node.
void installUnless(Engine& engine, const e::EssentialsController& essentials) {
    const auto core{essentials.core()};

    engine.keyword("unless");
    engine.node({
        "UnlessStmt",
        {
            e::helpers::nodeField("condition", true),
            e::helpers::nodeField("body", true)
        },
        {e::traits::Statement},
        "Negated conditional"
    });

    engine.parseRule(core.statementDomain, "unless", [core](p::ParserContext& ctx) {
        ctx.consume("unless");
        auto condition{ctx.parse(core.expressionDomain)};
        auto body{ctx.parse(core.statementDomain)};
        auto node{ast::Node::make("UnlessStmt")};
        node->set("condition", condition);
        node->set("body", body);

        return node;
    });

    engine.statement("UnlessStmt", [](const ast::Node& node, rt::RuntimeContext& ctx) {
        if(!ctx.eval(*node.child("condition")).truthy())
            ctx.exec(*node.child("body"));
    });
}

// A standalone engine feature: register a postfix operator with its own AST and evaluation rule. The token is not a renamed stock operator.
void installSquare(Engine& engine, const e::EssentialsController& essentials) {
    const auto domain{essentials.core().expressionDomain};

    novac::controllers::EngineFeature feature{"demo.square"};

    feature.version("1.0.0")
        .description("Postfix integer square")
        .provides("demo.square");

    feature.onInstall([domain](Engine& target) {
        target.ensureSymbol("!!");
        // Grouping is a custom prefix rule; reuse the inner expression AST.
        target.ensureSymbol("(");
        target.ensureSymbol(")");
        target.prefix(domain, "(", [domain](p::ParserContext& ctx) {
            ctx.consume("(");
            auto expression{ctx.parse(domain)};
            ctx.consume(")");
            return expression;
        });

        target.node({
            "SquareExpr",
            {e::helpers::nodeField("operand", true)},
            {novac::assets::traits::Expression},
            "Postfix integer square"
        });

        target.postfix(domain, "!!", 100,[](p::ParserContext&, ast::NodePtr operand, const novac::token::Token&) {
            auto node{ast::Node::make("SquareExpr")};
            node->set("operand", std::move(operand));
            return node;
        });

        target.expression("SquareExpr", [](const ast::Node& node, rt::RuntimeContext& ctx) {
            const std::int64_t x{ctx.eval(*node.child("operand")).asInt()};
            const auto result{x * x};
            if(result > std::numeric_limits<int>::max())
                throw std::runtime_error("Square overflow");
            return Value::integer(static_cast<int>(result));
        });
    });

    engine.install(feature);
}

// Give the type/memory bridge its own syntax: cell inverted8 secret = 42;
// The AST retains the type name. Execution allocates typed memory and binds an integer handle to 'secret' in the ordinary runtime environment.
void installCells(Engine& engine, const e::EssentialsController& essentials, Machine& machine) {
    const auto core{essentials.core()};

    engine.keyword("cell");
    engine.node({
        "CellDeclaration",
        {
            e::helpers::stringField("type", true),
            e::helpers::stringField("name", true),
            e::helpers::nodeField("value", true)
        },
        {e::traits::Statement},
        "Typed memory cell declaration"
    });

    engine.parseRule(core.statementDomain, "cell", [core](p::ParserContext& ctx) {
        ctx.consume("cell");

        const auto type{e::helpers::consumeIdentifier(ctx, "cell type")};
        const auto name{e::helpers::consumeIdentifier(ctx, "cell name")};

        ctx.consume("=");
        auto value{ctx.parse(core.expressionDomain)};

        ctx.consume(core.semicolonToken);
        auto node{ast::Node::make("CellDeclaration")};

        node->set("type", type);
        node->set("name", name);
        node->set("value", value);

        return node;
    });

    engine.statement("CellDeclaration", [&machine](const ast::Node& node, rt::RuntimeContext& ctx) {
        const auto value{ctx.eval(*node.child("value")).asInt()};
        const int id{machine.alloc(node.str("type"), value)};

        try {
            ctx.env().define(node.str("name"), Value::integer(id));
        } catch (...) {
            machine.release(id);
            throw;
        }
    });
}

// Native functions are registered by the host. Arguments are AST nodes, so
// the native is responsible for evaluating them (or deliberately not doing so).
void installNatives(e::EssentialsController& essentials, Machine& machine) {
    auto& natives{essentials.functionRegistry()};
    const auto integer = [](const ast::NodeList& args, rt::RuntimeContext& ctx, std::size_t n) {
        if(args.size() != n)
            throw std::runtime_error("Wrong native argument count");

        std::vector<int> values;
        values.reserve(n);
        for(const auto& arg : args)
            values.push_back(ctx.eval(*arg).asInt());
        return values;
    };

    natives.native("print", [](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        for(const auto& arg : args)
            std::cout << ctx.eval(*arg).toString();
        std::cout << '\n';
        return Value::voidValue();
    });

    natives.native("check", [](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        if(args.size() != 1 || !ctx.eval(*args[0]).truthy())
            throw std::runtime_error("Demo assertion failed");
        return Value::voidValue();
    });

    natives.native("pack_packet", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        const auto values{integer(args, ctx, 2)};
        return Value::integer(machine.packPacket(values[0], values[1]));
    });

    natives.native("alloc2", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        return Value::integer(machine.alloc("u2", integer(args, ctx, 1)[0]));
    });

    natives.native("alloc8", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        return Value::integer(machine.alloc("octet", integer(args, ctx, 1)[0]));
    });

    natives.native("alloc_inverted", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        return Value::integer(machine.alloc("inverted8", integer(args, ctx, 1)[0]));
    });

    natives.native("load", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        return Value::integer(machine.read(integer(args, ctx, 1)[0]));
    });

    natives.native("store", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        const auto values{integer(args, ctx, 2)};
        machine.write(values[0], values[1]);
        return Value::voidValue();
    });

    natives.native("address", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        return Value::integer(machine.address(integer(args, ctx, 1)[0]));
    });

    natives.native("raw", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        return Value::integer(machine.raw(integer(args, ctx, 1)[0]));
    });

    natives.native("copy_raw", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        const auto values{integer(args, ctx, 2)};
        machine.copyRaw(values[0], values[1]);
        return Value::voidValue();
    });

    natives.native("release", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        machine.release(integer(args, ctx, 1)[0]);
        return Value::voidValue();
    });

    natives.native("alive", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        return Value::boolean(machine.alive(integer(args, ctx, 1)[0]));
    });

    natives.native("bit", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        const auto values{integer(args, ctx, 2)};
        return Value::integer(machine.bit(values[0], values[1]));
    });

    natives.native("set_bit", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        const auto values{integer(args, ctx, 3)};
        machine.setBit(values[0], values[1], values[2]);
        return Value::voidValue();
    });

    natives.native("add_cells", [&machine, integer](const ast::NodeList& args, rt::RuntimeContext& ctx) {
        const auto values{integer(args, ctx, 2)};
        return Value::integer(machine.addCells(values[0], values[1]));
    });
}

// Source providers are also programmable. The filesystem resolver resolves
// relative includes against the importing file, not the process CWD.
void installSources(Engine& engine) {
    engine.install(src::standardPreprocessing());

    engine.pragma("enable_demo", [](const src::Directive&, src::PreprocessorContext& ctx) {
        ctx.define("DEMO_ENABLED");
    });

    // A virtual module makes #import and #include testable with only two files.
    // The source is intentionally embedded in this executable, not on disk.
    engine.sources().resolver("demo.virtual", [](const src::SourceRequest& req) -> std::optional<src::Source> {
        if(req.specifier == "demo-math.cn")
            return src::Source{"demo-math.cn", "demo-math.cn", "func triple(n) { return n * 3; }\n"};
        if(req.specifier == "demo-config.cn")
            return src::Source{"demo-config.cn", "demo-config.cn", "#define VIRTUAL_CONFIG\n"};
        return std::nullopt;
    });

    engine.sources().resolver("filesystem", [](const src::SourceRequest& req) -> std::optional<src::Source> {
        namespace fs = std::filesystem;

        fs::path path{req.specifier};
        if(path.is_relative() && !req.importer.empty())
            path = fs::path(req.importer).parent_path() / path;

        path = fs::weakly_canonical(path);
        std::ifstream input{path, std::ios::binary};

        if(!input)
            return std::nullopt;

        std::string text((std::istreambuf_iterator<char>(input)), {});

        if(input.bad())
            throw std::runtime_error("File read error: " + path.string());

        return src::Source{path.string(), path.string(), std::move(text)};
    });
}

// Interpreter entry point
int main(int argc, char** argv) {
    if(argc != 2) {
        std::cerr << "Usage: novac <source.cn>\n";
        return 2;
    }

    try {
        // Machine outlives all callbacks that capture it by reference.
        Machine machine;
        Engine engine;
        a::AtomicController atomic{engine};

        // Mix stock assets with a renamed stock operator and genuinely new features.
        atomic.use(a::literals::standard());
        atomic.standardNumericOperations().standardComparisonOperations();
        atomic.use(a::operations::logical({
            .andToken = "&&",
            .orToken = "or",
            .notToken = "!"
        }));
        atomic.own(std::make_unique<SaturatingAdd>());
        atomic.own(std::make_unique<BinaryLiteral>());

        // Customize existing features without changing their implementations.
        e::EssentialsControllerOptions options;
        options.variables.letKeyword = "var";
        options.functions.functionKeyword = "func";
        e::EssentialsController essentials{engine, options};
        essentials.installStandardCore();

        installRecipe(engine, essentials);
        installUnless(engine, essentials);
        installSquare(engine, essentials);
        installCells(engine, essentials, machine);
        installNatives(essentials, machine);
        installSources(engine);

        // Inspect the host-side types, then parse and execute the source file.
        machine.describe();

        const auto root{engine.parseSource(std::string(argv[1]))};

        engine.validate(*root); // Structural AST validation, not full static typing.
        (void)engine.eval(*root); // Fresh runtime context for this program.
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "NovaC: " << ex.what() << '\n';
        return 1;
    }
}