// test {"ref": "§4, 5, 19, 23, 32", "modes": ["check"], "error": "E2001.*(inherit.*lock)"}
lock class Base {
}
class Child {
    parent this public Base;
}
class Probe {
    main {
        Console.log <- 1;
    }
}
