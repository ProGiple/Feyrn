// test {"ref": "§16", "modes": ["check"], "error": "E2001.*(overload|lock|argument|match|cannot)"}
class Base {
}
class Child {
    parent this public Base;
}
class Probe {
    use {
        -arg obj: lock Base;
    }
    main {
        use <- new Child;
    }
}
