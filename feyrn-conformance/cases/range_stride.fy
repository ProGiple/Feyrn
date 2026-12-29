// test {"ref": "§5", "out": "135\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        sum: int = 0;
        for n in 1..<6 step 2 {
            sum = sum * 10 + n;
        } Console.log <- sum;
    }
}
