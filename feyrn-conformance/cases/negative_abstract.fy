// test {"ref": "§4, 5, 19, 23, 32", "modes": ["check"], "error": "E2001.*(abstract|contract)"}
contract Info {
    embody label (string);
}
class Probe {
    main {
        v = new Info;
    }
}
