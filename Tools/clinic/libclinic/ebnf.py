from typing import List, Dict, Tuple, Generator, Any
import re
import sys

def dprint(*args, **kwargs):
    if False:
        print(*args, **kwargs)

class ParseState:
    text: str
    rover: int
    line: int
    linestart: int

    _idpattern = re.compile(r'[a-zA-Z][a-zA-Z0-9_]*')

    def __init__(self, text:str):
        self.text = text
        self.rover = 0
        self.line = 1
        self.linestart = 0

    @property
    def ch(self) -> str:
        return self.text[self.rover:self.rover+1]

    @property
    def tail(self) -> str:
        return self.text[self.rover:]

    def syntaxerror(self, message:str):
        raise SyntaxError(f'[{self.line}:{self.rover - self.linestart+1}] {message}')

    def consume(self, l:int):
        assert(l >= 0)
        if not (self.rover+l <= len(self.text)):
            print(self.rover+l, len(self.text), len(self.tail))
        assert(self.rover+l <= len(self.text))
        for i in range(self.rover, self.rover+l):
            ch = self.text[i]
            if ch == '\n':
                self.line += 1
                self.linestart = i+1
        self.rover += l

    def skipchar(self, cond):
        while cond(self):
            self.consume(1)

    def skipspace(self):
        return self.skipchar(lambda ps:ps.ch.isspace())

    def skiptospace(self):
        return self.skipchar(lambda ps:not ps.ch.isspace())

    def expectstring(self, s):
        if not self.tail.startswith(s):
            self.syntaxerror(f"Expecting '{s}'")
        self.consume(len(s))

    def expectchar(self, cond, description):
        if not cond(self.ch):
            self.syntaxerror(f"Expecting {description}")
        self.consume(1)

    def rdchar(self, cond):
        oldrover = self.rover
        self.skipchar(cond)
        return self.text[oldrover:self.rover]

    def rdidentifier(self):
        idm = self._idpattern.match(self.tail)
        if not idm:
            self.syntaxerror(f"Expecting identifier")
        self.consume(len(idm.group(0)))
        return idm.group(0)

class UnwindPoint:
    ps:ParseState
    rover: int
    line: int
    linestart: int
    unwind: bool

    def __init__(self, ps:ParseState):
        self.ps = ps

    def __enter__(self):
        self.rover = self.ps.rover
        self.line = self.ps.line
        self.linestart = self.ps.linestart
        self.unwind = False
        return self

    def __exit__(self, exc_type, exc_value, traceback):
        if self.unwind or exc_type is SyntaxError:
            self.ps.rover = self.rover
            self.ps.line = self.line
            self.ps.linestart = self.linestart

class EBNFUnit:
    symbol: str | None

    def __init__(self, symbol: str | None = None):
        self.symbol = symbol

    # yield candidate matches
    # Each yield of size, symbol, data:
    # size - how much input has been consumed
    # symbol/None - what symbol has been completed
    # data - data for the symbol
    def _check(self, ps:ParseState, indent:str = '') -> Generator[Tuple[int, str, Any], Any, None]:
        ...

    def _checkrefs(self, units: Dict[str, 'EBNFUnit']):
        pass

class EBNFString(EBNFUnit):
    def __init__(self, s:str, isre:bool, symbol: str | None = None):
        super().__init__(symbol)
        self.s = s
        self.isre = isre
        ms = ''
        if isre:
            ms = s
        else:
            ms = re.escape(s)
        self.m = re.compile(ms)
        self.slen = len(s)

    def _check(self, ps, indent = ''):
        dprint(f'{indent}?str {self.s} against {ps.tail[:8]}')
        m = self.m.match(ps.tail)
        if m:
            mlen = m.end()-m.start()
            dprint(f'{indent}str {mlen} {self.symbol} {m.group(0)}')
            ps.consume(mlen)
            yield mlen, self.symbol, m.group(0)

    def __str__(self):
        return f'[{"re" if self.isre else "str"} {self.s}]'

class EBNFOpt(EBNFUnit):
    unit: EBNFUnit
    def __init__(self, unit: EBNFUnit, mincount:int, maxcount:int | None, symbol: str | None = None):
        super().__init__(symbol)
        self.unit = unit
        self.mincount = mincount
        self.maxcount = maxcount

    def _reccheck(self, ps, seq, start, indent):
        if self.maxcount is None or len(seq) < self.maxcount:
            for size, symbol, value in self.unit._check(ps, indent+'  '):
                seq.append((symbol, value))
                yield from self._reccheck(ps, seq, start+size, indent)
                seq.pop()
        yield start, self.symbol, seq

    def _check(self, ps, indent = ''):
        dprint(f'{indent}?opt {self.unit}')
        yield from self._reccheck(ps, [], 0, indent)

    def _checkrefs(self, units: Dict[str, EBNFUnit]):
        self.unit._checkrefs(units)

    def __str__(self):
        if self.mincount == 0 and self.maxcount == 1:
            return f'{{{self.unit}}}+'
        elif self.mincount == 0 and self.maxcount is None:
            return f'{{{self.unit}}}*'
        elif self.mincount == 1 and self.maxcount is None:
            return f'{{{self.unit}}}+'
        else:
            return f'{{{self.unit}}}[{"" if self.mincount is None else self.mincount}:{"" if self.maxcount is None else self.maxcount}]'

class EBNFSeq(EBNFUnit):
    seq: List[EBNFUnit]
    def __init__(self, seq: List[EBNFUnit], symbol: str | None = None):
        super().__init__(symbol)
        self.seq = seq

    def _reccheck(self, ps, seq, start, indent):
        if len(seq) == len(self.seq):
            ys = []
            for item in seq:
                if item[0] is None:
                    # unnamed things get unwrapped
                    item = item[1]
                if isinstance(item, list):
                    # naked lists get unwrapped
                    ys += item
                else:
                    ys.append(item)
            dprint(f'{indent}seq {start} {self.symbol} {ys}')
            yield start, self.symbol, ys
        else:
            dprint(f'{indent}?seq try {self.seq[len(seq)]} [{len(seq)+1}/{len(self.seq)}] against {ps.tail[:8]}')
            for size, symbol, value in self.seq[len(seq)]._check(ps, indent+'  '):
                seq.append((symbol, value))
                yield from self._reccheck(ps, seq, start+size, indent)
                seq.pop()

    def _check(self, ps, indent = ''):
        yield from self._reccheck(ps, [], 0, indent)

    def _checkrefs(self, units: Dict[str, EBNFUnit]):
        for unit in self.seq:
            unit._checkrefs(units)

    def __str__(self):
        return f'[seq {" ".join([str(item) for item in self.seq])}]'

class EBNFOr(EBNFUnit):
    seq: List[EBNFUnit]
    def __init__(self, seq: List[EBNFUnit], symbol: str | None = None):
        super().__init__(symbol)
        self.seq = seq

    def _check(self, ps, indent = ''):
        for i, unit in enumerate(self.seq):
            dprint(f'{indent}?or try {unit} [{i+1}/{len(self.seq)}] against {ps.tail[:8]}')
            for size, symbol, value in unit._check(ps, indent+'  '):
                dprint(f'{indent}or {size} {self.symbol} {(symbol, value)}')
                yield size, self.symbol, value if symbol is None else (symbol, value)

    def _checkrefs(self, units: Dict[str, EBNFUnit]):
        for unit in self.seq:
            unit._checkrefs(units)

    def __str__(self):
        return f'[or {" | ".join([str(item) for item in self.seq])}]'

class EBNFRef(EBNFUnit):
    name: str

    def __init__(self, name: str, symbol: str | None = None):
        super().__init__(symbol)
        self.name = name

    def _check(self, ps, indent = ''):
        dprint(f'{indent}?ref of {self.name} {self.unit.__class__.__name__} {self.unit.symbol} {self.unit}')
        for size, symbol, value in self.unit._check(ps, indent+'  '):
            if self.symbol is None:
                dprint(f'{indent}ref {size} - {(symbol, value)}')
                yield size, symbol, value
            else:
                dprint(f'{indent}ref {size} {self.symbol} {(symbol, value)}')
                yield size, self.symbol, (symbol, value)

    def _checkrefs(self, units: Dict[str, EBNFUnit]):
        if self.name not in units:
            raise SyntaxError(f"Reference to missing '{self.name}'")
        self.unit = units[self.name]

    def __str__(self):
        return f'{self.name}'

class EBNFAnyChars(EBNFUnit):

    def __init__(self, symbol: str | None = None):
        super().__init__(symbol)

    def _check(self, ps, indent = ''):
        for i in range(0, len(ps.text) - ps.rover):
            dprint(f'{indent}anychar {i} {self.symbol} {ps.text[ps.rover:ps.rover+i]}')
            yield i, self.symbol, ps.text[ps.rover:ps.rover+i]

    def __str__(self):
        return f'? any-char ?'

istagline = re.compile(r'[a-zA-Z][a-zA-Z0-9\-]*::[a-zA-Z][a-zA-Z0-9\-]*::[a-zA-Z][a-zA-Z0-9\-]*')
isidentifierstart = re.compile(r'[a-zA-Z]')
isidentifierstartmid = re.compile(r'[a-zA-Z0-9\-]')
isidentifier = re.compile(r'[a-zA-Z][a-zA-Z0-9\-]*')
isequals = re.compile(r'::=')
isor = re.compile(r'|')
isbra = re.compile(r'\[|\(|\{')

class EBNFBuilder:

    symbols: Dict[str, EBNFUnit]
    specialsequence: Dict[str, type[EBNFUnit]]

    def __init__(self) -> None:
        self.symbols = {}
        self.specialsequence = {
            'any-char': EBNFAnyChars,
        }

    def rdterminal(self, ps:ParseState) -> EBNFUnit:
        tail = ps.tail
        if tail.startswith("'"):
            quote = "'"
            isre = False
            ps.consume(1)
        elif tail.startswith('"'):
            quote = '"'
            isre = False
            ps.consume(1)
        elif tail.startswith('r"'):
            quote = '"'
            isre = True
            ps.consume(2)
        elif tail.startswith("r'"):
            quote = "'"
            isre = True
            ps.consume(2)
        else:
            ps.syntaxerror("Not an opening quote")
        s = ''
        tail = ps.tail
        while tail:
            if tail.startswith(quote):
                ps.consume(1)
                return EBNFString(s, isre)
            elif tail.startswith('\\'+quote):
                ps.consume(2)
                s += quote
            elif tail.startswith('\\n'):
                ps.consume(2)
                s += '\n'
            elif tail.startswith('\\t'):
                ps.consume(2)
                s += '\t'
            elif tail.startswith('\\r'):
                ps.consume(2)
                s += '\r'
            elif tail.startswith('\\f'):
                ps.consume(2)
                s += '\f'
            elif tail.startswith('\\b'):
                ps.consume(2)
                s += '\b'
            elif tail.startswith('\\\\'):
                ps.consume(2)
                s += '\\'
            else:
                assert(len(tail))
                s += tail[0]
                ps.consume(1)
            tail = ps.tail
        ps.syntaxerror("Unterminated string")

    def rdterm(self, ps:ParseState) -> EBNFUnit:
        tail = ps.tail
        if tail.startswith('(/'):
            ps.consume(1)
            ps.skipspace()
            alt = self.rdalternation(ps)
            ps.skipspace()
            ps.expectstring('/)')
            return EBNFOpt(alt, 0, 1)
        elif tail.startswith('(:'):
            ps.consume(1)
            ps.skipspace()
            alt = self.rdalternation(ps)
            ps.skipspace()
            ps.expectstring(':)')
            return EBNFOpt(alt, 0, None)
        elif tail.startswith('('):
            ps.consume(1)
            ps.skipspace()
            alt = self.rdalternation(ps)
            ps.skipspace()
            ps.expectstring(')')
            return alt
        elif tail.startswith('['):
            ps.consume(1)
            ps.skipspace()
            alt = self.rdalternation(ps)
            ps.skipspace()
            ps.expectstring(']')
            return EBNFOpt(alt, 0, 1)
        elif tail.startswith('{'):
            ps.consume(1)
            ps.skipspace()
            alt = self.rdalternation(ps)
            ps.skipspace()
            ps.expectstring('}')
            return EBNFOpt(alt, 0, None)

        try:
            with UnwindPoint(ps):
                return self.rdterminal(ps)
        except SyntaxError:
            pass
        id = ps.rdidentifier()
        return EBNFRef(id)

    def rdfactor(self, ps: ParseState) -> EBNFUnit:
        term = self.rdterm(ps)
        with UnwindPoint(ps) as up:
            ps.skipspace()
            ch = ps.ch
            if ch == '?':
                ps.consume(1)
                return EBNFOpt(term, 0, 1)
            elif ch == '*':
                ps.consume(1)
                return EBNFOpt(term, 0, None)
            elif ch == '+':
                ps.consume(1)
                return EBNFOpt(term, 1, None)
            elif ch == '-':
                ps.consume(1)
                ps.skipspace()
                term2 = self.rdterm(ps)
                return EBNFException(term, term2)
            up.unwind = True
            return term

    def rdconcatenation(self, ps: ParseState) -> EBNFUnit:
        seq = [self.rdfactor(ps)]
        while True:
            try:
                with UnwindPoint(ps):
                    ps.skipspace()
                    if ps.ch == ',':
                        ps.consume(1)
                        ps.skipspace()
                    seq.append(self.rdfactor(ps))
            except SyntaxError:
                if len(seq) == 1:
                    # Sequence of 1 thing can be just that one thing
                    return seq[0]
                else:
                    return EBNFSeq(seq)

    def rdalternation(self, ps: ParseState) -> EBNFUnit:
        seq = [self.rdconcatenation(ps)]

        while True:
            try:
                with UnwindPoint(ps):
                    ps.skipspace()
                    ps.expectstring('|')
            except SyntaxError:
                if len(seq) == 1:
                    # Or of 1 thing can be just that one thing
                    return seq[0]
                else:
                    return EBNFOr(seq)

            ps.skipspace()
            seq.append(self.rdconcatenation(ps))

    def expectrule(self, ps:ParseState):
        id = ps.rdidentifier()
        ps.skipspace()
        ps.expectstring('=')
        ps.skipspace()
        alt = self.rdalternation(ps)
        ps.skipspace()
        ps.expectchar(lambda x:x ==';' or x == '.', "'.' or ';'")
        self.symbols[id] = alt
        alt.symbol = id
        dprint(f'{id} = {alt}')

    def build(self, src: str):
        ps = ParseState(src)
        ps.skipspace()
        while ps.tail:
            ps.skipspace()
            with UnwindPoint(ps):
                self.expectrule(ps)
            ps.skipspace()

        for k, v in self.symbols.items():
            try:
                v._checkrefs(self.symbols)
            except SyntaxError:
                print(f'.. in {k}')
                raise
            
    def parse(self, key:str, src:str):
        ps = ParseState(src)
        for rover, symbol, value in self.symbols[key]._check(ps):
            print('RESULT!!!')
            print(rover, symbol, value)

def main():
    filename = 'c.ebnf'
    signame = 'function_definition_signature'

    with open(filename, 'r') as src:
        srctext = src.read()
    b = EBNFBuilder()
    b.build(srctext)

    test = '''
static PyObject *
deque_new(PyTypeObject *type, PyObject *args, PyObject *kwds)
'''
    b.parse(signame, test.strip())

main()
