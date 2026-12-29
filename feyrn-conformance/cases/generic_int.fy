// test {"ref": "§12", "out": "8\n", "modes": ["vm", "fbc"]}
class Holder<T> {
    field value: T;
    constructor {
        -arg x: T;
        value = x;
    } public get (T) => value;
}
class Probe {
    main {
        b: Holder<int> = new Holder<> <- 8;
        Console.log <- b.get;
    }
}
