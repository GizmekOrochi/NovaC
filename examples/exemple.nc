// NovaC generic interpreter demo (defined in app/main.cpp).
set x = 0;
set total = 0;

while (x < 5) {
    x = x + 1;
    if (x < 3) {
        total = total + 10;
    } else {
        total = total + x;
    }
}

// The unselected branch must not execute.
if (total < 0) {
    total = unknown;
}

{
    total = total + (5 + 5);
}
