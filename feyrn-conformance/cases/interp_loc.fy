// test {"ref": "FY-007", "modes": ["check"], "error": "Probe\\.fy:[0-9]+:[0-9]+: error\\[E2001\\].*missingName", "files": ["Other.fy", "Probe.fy"]}
class Probe {
    main {
        Console.log <- "$[missingName]";
    }
}
