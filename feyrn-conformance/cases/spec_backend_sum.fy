// test {"ref": "§34", "out": "55\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        s: int = 0;
        for i in 1..10 {
            s += i;
        } Console.log <- s;
    }
}
