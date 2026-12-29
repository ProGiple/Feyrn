// test {"ref": "FY-028", "out": "truefalse\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        Console.print <- true;
        Console.log <- false;
    }
}
