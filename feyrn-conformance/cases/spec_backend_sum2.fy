// test {"ref": "§34", "out": "120\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        s: int = 0;
        for i in 1..15 {
            s += i;
        } Console.log <- s;
    }
}
