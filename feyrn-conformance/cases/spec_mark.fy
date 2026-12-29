// test {"ref": "§7", "out": "true\n", "modes": ["vm", "fbc"]}
*runtime
*applicate <- Application.CLASS
public mark Label {
}
*label
class Demo {
}
class Probe {
    main {
        v: Class = classOf(Demo);
        Console.log <- v.hasMark <- classOf(Label);
    }
}
