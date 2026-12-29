// test {"ref": "§19", "out": "10\n", "modes": ["vm", "fbc"]}
frame ABase {
    field x: int = 3;
    field y: int = 2;
}
frame BBase {
    field z: int = 7;
}
frame Combined = ABase - y + BBase;
class Probe {
    main {
        a = new Combined;
        Console.log <- a.x + a.z;
    }
}
