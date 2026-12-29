// test {"ref": "§5", "out": "4321\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        sum: int = 0;
        for-reverse n in 1..<5 {
            sum = sum * 10 + n;
        } Console.log <- sum;
    }
}
