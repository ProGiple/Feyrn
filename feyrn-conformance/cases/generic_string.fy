// test {"ref": "§12", "out": "word\n", "modes": ["vm", "fbc"]}
class Holder<T> {
    field value: T;
    constructor {
        -arg x: T;
        value = x;
    } public get (T) => value;
}
class Probe {
    main {
        b: Holder<string> = new Holder<> <- "word";
        Console.log <- b.get;
    }
}
