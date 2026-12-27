"""Finds out which of a function's variables its pointers may lead to.

An inline function keeps the address of its object in a variable, so most variables have their address in memory.
But only a call, or a store to other memory, makes an address known outside of the function. A pointer that comes
from there cannot lead to any other variable. The original's compiler goes by this as well.
"""
import re

NAMED = r"[%@][\w.$\"-]+"
VALUE = re.compile(rf"(?!%\"?(?:struct|class|union)\.){NAMED}")  # not the types
DEFINITION = re.compile(rf"^  ({NAMED}) = (.*)$")
STORE = re.compile(rf"^  store (.*), ptr ({NAMED})(?:, align \d+)?(?:, !.*)?$")
LOAD = re.compile(rf"load .*?, ptr ({NAMED})")
MEMBER = re.compile(rf"getelementptr .*?, ptr ({NAMED})")
COPY = re.compile(r"@llvm\.mem(?:cpy|move)\.[\w.]*\(([^,]*), ([^,]*),")
CALL = re.compile(r"\b(?:call|invoke) ")

# All memory but the variables of the function, and what a pointer that comes from there leads to.
OUTSIDE = "outside"


class Pointers:
    """Where each pointer of a function may lead to, whatever way the code takes."""

    def __init__(self, lines, harmless):
        """`harmless` finds the calls that do not keep the addresses they get."""
        definitions = [m.groups() for line in lines if (m := DEFINITION.match(line))]
        self.variables = {name for name, body in definitions if body.startswith("alloca ")}
        self.targets = {name: set() for name, _ in definitions} | {name: {name} for name in self.variables}
        self.contents = {place: set() for place in self.variables} | {OUTSIDE: {OUTSIDE}}
        steps = [step for line in lines if (step := self.step(line, harmless))]
        size = None
        while size != (size := sum(map(len, [*self.targets.values(), *self.contents.values()]))):
            for step, *names in steps:
                step(*names)

    def step(self, line, harmless):
        """What an instruction does with addresses: a method, and the names to call it with."""
        if m := STORE.match(line):
            return self.store, VALUE.findall(m[1]), m[2]
        m = DEFINITION.match(line)
        name, body = m.groups() if m else (None, line)
        if m := COPY.search(body):
            return self.copy, m[1].split()[-1], m[2].split()[-1]
        if CALL.search(body):
            return None if harmless.search(body) else (self.call, name, VALUE.findall(body))
        if not name or name in self.variables:
            return None
        if m := LOAD.match(body):
            return self.load, name, m[1]
        m = MEMBER.match(body)
        return self.derive, name, [m[1]] if m else VALUE.findall(body)

    def leads(self, name):
        """The variables that this pointer may lead to, and OUTSIDE."""
        found = self.targets.get(name, {OUTSIDE})  # an argument or a global
        return found | self.contents[OUTSIDE] if OUTSIDE in found else found

    def derive(self, name, values):
        for value in values:
            self.targets[name] |= self.leads(value)

    def load(self, name, pointer):
        for place in self.leads(pointer):
            self.targets[name] |= self.contents[place]

    def store(self, values, pointer):
        for place in self.leads(pointer):
            for value in values:
                self.contents[place] |= self.leads(value)

    def copy(self, target, source):
        for place in self.leads(target):
            for other in self.leads(source):
                self.contents[place] |= self.contents[other]

    def call(self, name, values):
        """A call may put any address that it can get at into any memory that it can get at."""
        reached = self.contents[OUTSIDE]
        for value in values:
            reached |= self.leads(value)
        for place in list(reached):
            reached |= self.contents[place]
        for place in reached:
            self.contents[place] = reached
        if name:
            self.targets[name] |= reached
