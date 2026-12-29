// test {"ref": "§20", "out": "10\ndone\n", "modes": ["vm", "fbc"]}
class Note {
    public field x: int = 10;
    destructor {
        Console.log <- "done";
    }
}
class Probe {
    main {
        manual v: Note = new Note;
        Console.log <- v.x;
        delete v;
    }
}
