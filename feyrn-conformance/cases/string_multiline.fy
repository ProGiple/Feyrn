// test {"ref": "§26", "out": "first\nsecond\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        text: string = """first
second""";
        Console.log <- text;
    }
}
