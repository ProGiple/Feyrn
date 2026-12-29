// test {"ref": "FY-006", "modes": ["check"], "error": "E1001.*(parse|interpol|expected|token)"}
class Probe {
    main {
        Console.log <- "$[10 20]";
    }
}
