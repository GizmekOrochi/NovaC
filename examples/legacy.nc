func factorial(n) {
    if n <= 1 {
        return 1;
    }
    return n * factorial(n - 1);
}

func main() {
    print(20 + 22);
    print(factorial(5));
    return 0;
}
