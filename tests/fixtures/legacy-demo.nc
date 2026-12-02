// NovaC API showcase. Run this file with the companion main.cpp.
// This is an example of a language assembled through the public C++ API.
// The two virtual sources below are provided by main.cpp; no other file is needed.
#pragma enable_demo
#import "demo-math.cn"
#import "demo-math.cn"
#include "demo-config.cn"

// A second function syntax, implemented by a custom parser in main.cpp.
recipe weird [left -> right] yields left * 10 + right;

// A regular function, with recursion and a return statement.
func factorial(n) {
    if n <= 1 { return 1; }
    return n * factorial(n - 1);
}

func gcd(a, b) {
    while b != 0 {
        var r = a % b;
        a = b;
        b = r;
    }
    return a;
}

#ifdef DEMO_ENABLED
func main() {
    // A virtual #include defines a preprocessing symbol, and #import is idempotent.

#ifdef VIRTUAL_CONFIG

    check(triple(14) == 42);
    print("[preprocessor] virtual module: ", triple(14));
    
#else

    check(false);

#endif

    // Stock integer, floating-point, string and Boolean literals.
    print("[atomic] ", 2 + 3 * 4, ", ", 3.5 + 2.25, ", ", true && !false);

    check(2 + 3 * 4 == 14);
    check(20 / 4 == 5 && 20 % 3 == 2 && -2 < 0);
    check(10 >= 10 && 9 <= 10 && 9 != 10);
    check(false or true);

    print("[custom literal] ", 0b101010);

    check(0b101010 == 42);

    print("[custom operator] ", 250 +| 20);

    check(250 +| 20 == 255);
    check(12 +| 20 == 32);

    // New postfix syntax registered directly through the engine API.
    check(6!! + 6 == 42);
    check((2 + 3)!! == 25);
    print("[custom postfix] ", 6!!);
    check(20 - 8 == 12 && 2 * 6 == 12);
    check(!(false && true));
    print("[string literal] NovaC");

    // 'var' is a renamed existing Essentials feature, not a new parser.
    var sum = 0;
    var i = 0;
    for (i = 0; i < 5; i = i + 1) { 
        sum = sum + i; 
        }

    while i > 0 { 
        i = i - 1; 
    }

    if sum == 10 { 
        print("[flow] sum=", sum); 
        }   
    else { 
        check(false); 
        }

    { 
        var local = 99; 
        check(local == 99); 
    }

    unless i != 0 {
        print("[custom statement] unless executed");
    }
    check(i == 0);

    // Shadowing: the inner binding must not modify the outer binding.

    var outer = 42;
    {
        var outer = 7; check(outer == 7);
    }
    check(outer == 42);

    // Both function syntaxes use the existing function runtime.
    print("[functions] factorial=", factorial(5), ", weird=", weird(4, 2));

    check(factorial(5) == 120 && weird(4, 2) == 42);
    check(gcd(84, 30) == 6);

    print("[aggregate] packed Packet from script: ", pack_packet(3, 42));

    check(pack_packet(3, 42) == 171);

    // These are actual typed allocations, not fake arrays of integers.
    var a = alloc2(1);
    var b = alloc2(2);
    var c = alloc2(3);
    var d = alloc2(0);

    print("[memory] packed offsets: ", address(a), ", ", address(b), ", ", address(c), ", ", address(d));
    check(address(a) == 0 && address(b) == 2 && address(c) == 4 && address(d) == 6);

    store(a, 3);
    check(load(a) == 3 && load(b) == 2);

    set_bit(a, 1, 0);
    check(bit(a, 0) == 1 && bit(a, 1) == 0 && load(a) == 1);

    // Custom declaration grammar backed by the existing type/memory assets.
    cell octet normal = 42;
    cell inverted8 coded = 42;
    print("[storage] logical=", load(coded), ", physical=", raw(coded));

    check(load(coded) == 42 && raw(coded) == 213);
    copy_raw(coded, normal);
    print("[custom memory operation] raw copy -> ", load(normal));
    check(load(normal) == 213);

    // Unlike ordinary +| on legacy values, this native checks the TypeIds.
    var delta = alloc8(100);
    var result = add_cells(normal, delta);
    check(load(result) == 255);
    print("[typed operation] add_cells -> ", load(result));

    release(a);
    check(!alive(a));

    var reused = alloc2(2);
    check(address(reused) == 0);
    print("[memory] released slot reused at bit ", address(reused));

    var secret = alloc_inverted(7);
    check(load(secret) == 7 && raw(secret) == 248);

    // Explicit cleanup of every remaining managed memory allocation.
    release(secret);
    release(reused);
    release(b);
    release(c);
    release(d);
    release(normal);
    release(coded);
    release(delta);
    release(result);
    check(!alive(result));
    print("All demo checks passed.");
    return 0;
}

#else
@@@ invalid text skipped by preprocessing @@@
#endif
