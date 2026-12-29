// test {"ref": "§13", "out": "11\n8\n", "modes": ["vm", "fbc"]}
class First {
    public field code: int = 11;
}
class Second {
    public field code: int = 22;
}
class Both {
    extend this public First, Second;
    chain field alias = Second.code;
}
class Probe {
    main {
        v = new Both;
        v.alias = 8;
        Console.log <- v.First.code;
        Console.log <- v.Second.code;
    }
}
