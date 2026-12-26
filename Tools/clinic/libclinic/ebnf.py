from typing import List, Dict, Tuple, Generator, Any
import re

def dprint(*args, **kwargs):
    if False:
        print(*args, **kwargs)

class ENBFParseState:
    text: str
    rover: int

    def __init__(self, text:str):
        self.text = text
        self.rover = 0

    @property
    def tail(self) -> str:
        return self.text[self.rover:]

    def consume(self, l:int):
        self.rover += l

class EBNFUnit:
    symbol: str | None

    def __init__(self, symbol: str | None = None):
        self.symbol = symbol

    # yield candidate matches
    # Each yield of size, symbol, data:
    # size - how much input has been consumed
    # symbol/None - what symbol has been completed
    # data - data for the symbol
    def _check(self, ps:ENBFParseState, indent:str = '') -> Generator[Tuple[int, str, Any], Any, None]:
        ...

    def _checkrefs(self, units: Dict[str, 'EBNFUnit']):
        pass

class EBNFString(EBNFUnit):
    def __init__(self, s:str, symbol: str | None = None):
        super().__init__(symbol)
        self.s = s
        ms = ''
        if s.startswith('%re%'):
            ms = s[4:]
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
        return f'[str {self.s}]'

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
        return f'<{self.name}>'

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

    def skipchar(self, line, rover, cond):
        l = len(line)
        while rover < l and cond(line[rover]):
            rover += 1
        return rover

    def skipspace(self, line, rover):
        return self.skipchar(line, rover, lambda x:x.isspace())

    def skiptospace(self, line, rover):
        return self.skipchar(line, rover, lambda x:not x.isspace())

    def skipstring(self, line, rover, s):
        if line[rover:].startswith(s):
            return rover+len(s)
        raise SyntaxError(f"Expecting '{s}'")

    def rdchar(self, line, rover, cond):
        nextrover = self.skipchar(line, rover, cond)
        return nextrover, line[rover:nextrover]

    def rdidentifier(self, line, rover):
        if rover >= len(line) or not isidentifierstart.fullmatch(line[rover]):
            raise SyntaxError(f'Identifier not found: {line[rover:rover+8]}')
        nextrover, id = self.rdchar(line, rover+1, lambda x:isidentifierstartmid.fullmatch(x))
        return nextrover, line[rover]+id

    def rditem(self, line:str, rover:int) -> Tuple[int, EBNFUnit]:
        ...

    def rdescapedstring(self, line, rover, term):
        startrover = rover
        end = len(line)
        s = ''
        while rover < end:
            ch = line[rover]
            rover, isterm = term(line, rover)
            if isterm:
                return rover, s
            elif ch == '\\':
                rover += 1
                if rover >= end:
                    raise SyntaxError(f'Unterminated string {line[startrover:]}')
                ch = line[rover]
                if ch == 'n':
                    s += '\n'
                elif ch == 'r':
                    s += '\r'
                elif ch == 't':
                    s += '\t'
                elif ch == 'b':
                    s += '\b'
                elif ch == 'f':
                    s += '\f'
                else:
                    s += ch
            else:
                s += ch
            rover += 1
        rover, isterm = term(line, rover)
        if isterm:
            return rover, s
        raise SyntaxError(f'Unterminated string {line[startrover:]}')

    def rdtospace(self, line, rover):
        nextrover = self.skiptospace(line, rover)
        return nextrover, line[rover:nextrover]

    def rdsequence(self, line: str, rover:int) -> Tuple[int, EBNFUnit]:
        rover, item = self.rditem(line, rover)
        seq = [item]
        validto = rover
        while True:
            oldrover = rover
            rover = self.skipspace(line, rover)
            if oldrover == rover:
                break
            oldrover = rover
            try:
                rover, item = self.rditem(line, rover)
            except SyntaxError:
                break
            seq.append(item)
            validto = rover

        # Sequence of 1 thing can be just that one thing
        if len(seq) == 1:
            return validto, seq[0]

        return validto, EBNFSeq(seq)

    def rdorsequence(self, line: str, rover:int) -> Tuple[int, EBNFUnit]:
        rover, item = self.rdsequence(line, rover)
        seq = [item]
        validto = rover

        l = len(line)
        while True:
            oldrover = rover
            rover = self.skipspace(line, rover+1)
            if oldrover == rover:
                break
            try:
                rover = self.skipstring(line, rover, '|')
            except SyntaxError:
                break
            rover = self.skipspace(line, rover+1)
            rover, item = self.rdsequence(line, rover)
            seq.append(item)
            validto = rover

        # Or of 1 thing can be just that one thing
        if len(seq) == 1:
            return validto, seq[0]

        return validto, EBNFOr(seq)

    def build(self, src: str):
        line = ''
        for srcline in src.splitlines():
            if srcline == '':
                if line:
                    self.buildline(line)
                    line = ''
            elif srcline[0].isspace():
                line += srcline
            else:
                if line:
                    self.buildline(line)
                line = srcline
        if line:
            self.buildline(line)

        for k, v in self.symbols.items():
            v._checkrefs(self.symbols)
            

    def parse(self, key:str, src:str):
        ps = ENBFParseState(src)
        for rover, symbol, value in self.symbols[key]._check(ps):
            print('RESULT!!!')
            print(rover, symbol, value)

class ChubekEBNFBuilder(EBNFBuilder):

    def rditem(self, line: str, rover: int) -> Tuple[int, EBNFUnit]:
        if rover >= len(line):
            raise SyntaxError('No text to read item')
        ch = line[rover]

        if ch == "'":
            nextrover, item = self.rdescapedstring(line, rover+1, lambda line, rover: (rover+1, True) if rover < len(line) and line[rover] == "'" else (rover, False))
            return self.skipspace(line, nextrover), EBNFString(item)

        elif ch == '"':
            nextrover, item = self.rdescapedstring(line, rover+1, lambda line, rover: (rover+1, True) if rover < len(line) and line[rover] == '"' else (rover, False))
            return self.skipspace(line, nextrover+1), EBNFString(item)

        elif ch == '(':
            return self.rdtoket(line, self.skipspace(line, rover+1), ')')

        elif ch == '[':
            return self.rdtoket(line, self.skipspace(line, rover+1), ']')

        elif ch == '{':
            return self.rdtoket(line, self.skipspace(line, rover+1), '}')

        elif ch == '?':
            nextrover = self.skipspace(line, rover+1)
            nextrover, id = self.rdtospace(line, nextrover)
            if not isidentifier.fullmatch(id):
                raise SyntaxError(f'Bad identifier: {id}')
            nextrover = self.skipspace(line, nextrover)
            nextrover = self.skipstring(line, nextrover, '?')
            nextrover = self.skipspace(line, nextrover)

            if id not in self.specialsequence:
                raise SyntaxError(f"Unknown special sequence: '{id}'")
            
            return nextrover, self.specialsequence[id]()

        elif isidentifier.fullmatch(ch):
            nextrover, id = self.rdtospace(line, rover)
            if not isidentifier.fullmatch(id):
                raise SyntaxError(f'Bad identifier: {id}')
            return self.skipspace(line, nextrover), EBNFRef(id)

        else:
            raise SyntaxError(f"Item not recognised: {line[rover:]}")

    def rdtoket(self, line: str, rover: int, ket: str) -> Tuple[int, EBNFUnit]:
        rover, item = self.rdorsequence(line, rover)
        if rover >= len(line) or line[rover] != ket:
            raise SystemError(f"Expecting a '{ket}'")
        if ket == ')':
            return self.skipspace(line, rover+1), item
        elif ket == '}':
            return self.skipspace(line, rover+1), EBNFOpt(item, 0, None)
        elif ket == ']':
            return self.skipspace(line, rover+1), EBNFOpt(item, 0, 1)
        else:
            raise SystemError(f"Unrecognised ket '{ket}'")

    def buildsymbol(self, line: str, rover: int):
        nextrover, id = self.rdtospace(line, rover)
        if not isidentifier.fullmatch(id):
            raise SyntaxError(f'Bad identifier: {id}')

        rover = self.skipspace(line, nextrover)
        rover = self.skipstring(line, rover, '::=')
        rover = self.skipspace(line, rover)
        rover, item = self.rdorsequence(line, rover)
        item.symbol = id
        self.symbols[id] = item
        # print(f'{id} = {item}')
        return rover

    def buildline(self, line: str):
        if line[0] == '+':
            return
        if istagline.fullmatch(line):
            return
        rover = 0
        end = len(line)
        while rover < end:
            ch = line[rover]
            if isidentifier.fullmatch(ch):
                rover = self.buildsymbol(line, rover)
                if rover < len(line):
                    raise SyntaxError(f"Unexpected characters at line end: '{line[rover:]}'")
            else:
                raise SyntaxError(f"Unrecognised line: {line[rover:rover+20]}")


class WMichEBNFBuilder(EBNFBuilder):

    startswithref = re.compile(r'<[a-zA-Z][a-zA-Z0-9\-]*>((\s|}).*|)')

    def rditem(self, line: str, rover: int) -> Tuple[int, EBNFUnit]:
        if rover >= len(line):
            raise SyntaxError('No text to read item')
        ch = line[rover]

        if ch == '|' and rover+1 < len(line) and line[rover+1].isspace():
            raise SyntaxError('Not an item')

        elif self.startswithref.fullmatch(line[rover:]):
            # reference to another definition
            rover, id = self.rdidentifier(line, rover+1)
            rover = self.skipstring(line, rover, '>')
            return rover, EBNFRef(id)

        elif ch == '{' and rover+1 < len(line) and not line[rover+1].isspace():
            # '{' followed by a non-space is a repeat/optional group
            return self.rdtoket(line, rover+1)

        elif ch == '?':
            nextrover = self.skipspace(line, rover+1)
            nextrover, id = self.rdidentifier(line, nextrover)
            nextrover = self.skipspace(line, nextrover)
            nextrover = self.skipstring(line, nextrover, '?')

            if id not in self.specialsequence:
                raise SyntaxError(f"Unknown special sequence: '{id}'")
            
            return nextrover, self.specialsequence[id]()

        else:
            def term(line, rover):
                if rover >= len(line):
                    return rover, True
                elif line[rover].isspace():
                    return rover, True
                else:
                    return rover, False
                
            nextrover, item = self.rdescapedstring(line, rover, term)
            return nextrover, EBNFString(item)

    def rdtoket(self, line: str, rover: int) -> Tuple[int, EBNFUnit]:
        rover, item = self.rdorsequence(line, rover)
        if rover >= len(line) or line[rover] != '}':
            raise SystemError(f"Expecting a '}}', but got '{line[rover:rover+20]}'")
        rover += 1
        if rover >= len(line):
            raise SyntaxError(f"Expecting }}?, }}* or }}+ not '{line[rover:rover+8]}'")
        if line[rover] == '?':
            # {<stuff>}? is 0 or 1
            lo = 0
            hi = 1
            rover += 1
        elif line[rover] == '*':
            # {<stuff>}* is 0 or more
            lo = 0
            hi = None
            rover += 1
        elif line[rover] == '+':
            # {<stuff>}+ is 1 or more
            lo = 1
            hi = None
            rover += 1
        else:
            raise SyntaxError(f"Expecting }}?, }}* or }}+ not '{line[rover:rover+8]}'")
        return rover, EBNFOpt(item, lo, hi)

    def buildsymbol(self, line: str, rover: int):
        rover, id = self.rdidentifier(line, 1)
        rover = self.skipstring(line, rover, '>')
        rover = self.skipspace(line, rover)
        rover = self.skipstring(line, rover, '::=')
        rover = self.skipspace(line, rover)
        rover, item = self.rdorsequence(line, rover)
        item.symbol = id
        self.symbols[id] = item
        dprint(f'{id} = {item}')
        return rover

    def buildline(self, line: str):
        dprint(line)
        if line[0] == '<':
            self.buildsymbol(line, 0)
            return
        if len(line) == 0:
            return
        raise SyntaxError(f"Line not recognised: {line}")

def main():
    # filename = 'c.ebnf'
    # ebnfdialect = ChubekEBNFBuilder
    # signame = 'fun-signature'
    filename = 'c1.ebnf'
    ebnfdialect = WMichEBNFBuilder
    signame = 'function-definition-signature'

    with open(filename, 'r') as src:
        srctext = src.read()
    b = ebnfdialect()
    b.build(srctext)

    test = '''
static PyObject *
deque_new(PyTypeObject *type, PyObject *args, PyObject *kwds)
'''
    b.parse(signame, test.strip())

main()
