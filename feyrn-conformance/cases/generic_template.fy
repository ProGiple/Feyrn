// test {"ref": "§15", "out": "A\nB\n", "modes": ["vm", "fbc"]}
template Printable {
    embody label (string);
}
class LabelA {
    label (string) => "A";
}
class LabelB {
    label (string) => "B";
}
class Probe {
    show {
        -arg obj: Printable;
        Console.log <- obj.label;
    }
    main {
        show <- new LabelA;
        show <- new LabelB;
    }
}
