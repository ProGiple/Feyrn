// test {"ref": "§34", "out": "210\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        s: int = 0;
        for i in 1..20 {
            s += i;
        } Console.log <- s;
    }
}
