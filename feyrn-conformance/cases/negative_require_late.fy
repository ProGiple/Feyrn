// test {"ref": "§1–5, 18, 29, 31", "modes": ["check"], "error": "E1001.*require"}
class Probe {
    main {
        Console.log <- 1;
        require true;
    }
}
