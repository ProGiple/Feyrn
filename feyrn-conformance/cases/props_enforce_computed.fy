// test {"ref": "FY-049", "modes": ["check"], "error": "E2001.*(exceeding props.maxStructuresPerFile)", "props": "props LocalTest { prop maxStructuresPerFile { return (2 - 1); } }"}
class Spare {
}
class Probe {
    main {
        Console.log <- 1;
    }
}
