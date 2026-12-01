#include <NovaC.hpp>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: novac <source.nc>\n";
        return 2;
    }
    try {
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("Impossible d'ouvrir le fichier");
        std::string source((std::istreambuf_iterator<char>(input)), {});
        if (input.bad()) throw std::runtime_error("Erreur de lecture");
        novac::controllers::EngineController engine;
        novac::assets::atomic::AtomicController atomic(engine);
        atomic.use(novac::assets::atomic::literals::standard());
        atomic.use(novac::assets::atomic::operations::numeric({.add = "+", .subtract = "-", .multiply = "*", .divide = "/", .modulo = "%", .negate = "-"}));
        atomic.use(novac::assets::atomic::operations::comparison({.equal = "==", .notEqual = "!=", .less = "<", .lessEqual = "<=", .greater = ">", .greaterEqual = ">="}));
        atomic.use(novac::assets::atomic::operations::logical({.andToken = "&&", .orToken = "||", .notToken = "!"}));
        novac::assets::essentials::EssentialsController essentials(engine);
        essentials.installStandardCore();
        essentials.functionRegistry().native("print", [](const novac::ast::NodeList& args, novac::runtime::RuntimeContext& ctx) {
            for (const auto& arg : args) std::cout << ctx.eval(*arg).toString();
            std::cout << '\n';
            return novac::runtime::Value::voidValue();
        });
        const auto root = engine.parse(source);
        engine.validate(*root);
        (void)engine.eval(*root);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "NovaC: " << e.what() << '\n';
        return 1;
    }
}
