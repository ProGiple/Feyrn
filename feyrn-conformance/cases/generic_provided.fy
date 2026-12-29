// test {"ref": "§27", "out": "47\n", "modes": ["vm", "fbc"]}
frame Config {
    field n: int = 47;
}
class Probe {
    show {
        provided -arg cfg: Config;
        Console.log <- cfg.n;
    }
    *auto-providing
    run {
        show;
    }
    main {
        cfg: Config = new Config;
        provide cfg {
            run;
        }
    }
}
