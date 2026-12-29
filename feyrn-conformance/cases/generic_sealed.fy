// test {"ref": "§4", "out": "red\nblue\n", "modes": ["vm", "fbc"]}
sealed class Tone {
}
class Red {
    parent this public Tone;
}
class Blue {
    parent this public Tone;
}
class Probe {
    describe (string) {
        -arg t: Tone;
        return when t {
            as Red => "red";
            as Blue => "blue";
        };
    }
    main {
        Console.log <- describe <- new Red;
        Console.log <- describe <- new Blue;
    }
}
