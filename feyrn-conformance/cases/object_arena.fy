// test {"ref": "§28", "out": "8\n", "modes": ["vm", "fbc"]}
class Note {
    public field value: int = 8;
}
class Probe {
    main {
        arena 1024 {
            x = new Note;
            Console.log <- x.value;
        }
    }
}
