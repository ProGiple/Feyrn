// test {"ref": "§1.1", "out": "30\nok\n", "modes": ["vm", "fbc"]}
class Probe {
    parts (int, int, string) {
        return 10, 20, "ok";
    }
    main {
        a, tail = parts;
        Console.log <- a + tail[0];
        Console.log <- tail[1];
    }
}
