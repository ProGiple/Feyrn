// test {"ref": "§16", "modes": ["check"]}
class Base {
}
class Probe {
    use {
        -arg obj: lock Base;
    }
    main {
        use <- new Base;
    }
}
