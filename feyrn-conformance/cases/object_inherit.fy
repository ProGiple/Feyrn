// test {"ref": "§13", "out": "9\n", "modes": ["vm", "fbc"]}
class Parent {
    public read (int) => 4;
}
class Child {
    parent this public Parent;
    public override read (int) => 9;
}
class Probe {
    main {
        v: Parent = new Child;
        Console.log <- v.read;
    }
}
