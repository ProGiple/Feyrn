// test {"ref": "§20", "out": "8\nend\n", "modes": ["vm", "fbc"]}
scoped class Note {
    public field value: int = 8;
    destructor {
        Console.log <- "end";
    }
}
class Probe {
    main {
        scoped x: Note = new Note;
        Console.log <- x.value;
    }
}
