from ebnf import UnitResult
from typing import Any, List

class CEBNF:
    ebnftoclass = {}

    @classmethod
    def build(cls, value: Any, *args, **kwargs):
        raise NotImplemented

    @classmethod
    def expect(cls, spec:UnitResult, *args, **kwargs):
        assert(isinstance(spec, UnitResult))
        assert(isinstance(spec.symbol, str))
        ebnfspec = cls.ebnftoclass.get(spec.symbol, None)
        assert(ebnfspec)
        assert(ebnfspec[0] == cls)
        assert(isinstance(spec.value, ebnfspec[1]))
        return cls.build(spec.value, *args, **kwargs)

    @classmethod
    def convert(cls, items):
        result = []
        for item in items:
            if isinstance(item, str):
                result.append(item)
            elif isinstance(item, UnitResult):
                ebnfspec = cls.ebnftoclass[item.symbol]
                assert(isinstance(item.value, ebnfspec[1]))
                result.append(ebnfspec[0].build(item.value))
            else:
                assert(isinstance(item, list))
                result.append(cls.convert(item))
        return result

    def __hash__(self) -> int:
        return hash((self.__class__,))

    def __eq__(self, other):
        return isinstance(other, self.__class__)

def cebnf(name:str, value:type):
    def cebnf(cls: type)->type:
        CEBNF.ebnftoclass[name] = (cls, value)
        return cls
    return cebnf

@cebnf('w', str)
class CW(CEBNF):
    def __init__(self) -> None:

    @classmethod
    def build(cls, value):
        return cls()

@cebnf('identifier', str)
class CIdentifier(CEBNF):
    def __init__(self, name, oftype, storage_class_specifier) -> None:
        self.name = name

    @classmethod
    def build(cls, value, oftype, storage_class_specifier):
        return cls(value, oftype, storage_class_specifier)

    def __hash__(self) -> int:
        return hash((super().__hash__(), self.name))

    def __eq__(self, other):
        return super().__eq__(other) and self.name == other.name

class CTypeIdentifier(CIdentifier):
    def __init__(self, name, oftype, storage_class_specifier) -> None:
        super().__init__(name)
        self.oftype = oftype
        self.storage_class_specifier = storage_class_specifier

    @classmethod
    def build(cls, value, oftype, storage_class_specifier):
        return cls(value, oftype, storage_class_specifier)

    def __hash__(self) -> int:
        return hash((super().__hash__(), self.oftype, self.storage_class_specifier))

    def __eq__(self, other):
        return super().__eq__(other) and self.oftype == other.oftype and self.storage_class_specifier == other.storage_class_specifier

class CFunction(CEBNF):
    def __init__(self, parameters, varargs):
        self.parameters = parameters
        self.varargs = varargs

    def __hash__(self) -> int:
        return hash((self.__class__, self.parameters, self.varargs))

    def __eq__(self, other):
        if not isinstance(other, self.__class__):
            return False
        return self.varargs == other.varargs and self.parameters == other.parameters

class CArray(CEBNF):
    def __init__(self, dimension):
        self.dimension = dimension

    def __hash__(self) -> int:
        return hash((self.__class__, self.dimension))

    def __eq__(self, other):
        if not isinstance(other, self.__class__):
            return False
        return self.dimension == other.dimension

class CSpecifier(CEBNF):
    @staticmethod
    def build(spec: UnitResult):
        assert(spec.symbol == 'type_specifier')
        assert(isinstance(spec.value, UnitResult))
        assert(isinstance(spec.value.symbol, str))
        if (spec.value.symbol.startswith('kw_')):
            return CSpecifierBuiltIn.build(spec.value)
        elif (spec.value.symbol == 'struct_or_union_specifier'):
            return CSpecifierStructOrUnion.build(spec.value)
        elif (spec.value.symbol == 'enum_specifier'):
            return CSpecifierEnum.build(spec.value)
        elif (spec.value.symbol == 'typedef_name'):
            return CSpecifierTypedef.build(spec.value)
        else:
            assert(False)

class CSpecifierBuiltIn(CEBNF):
    def __init__(self, which):
        self.which = which

    @classmethod
    def build(cls, spec: UnitResult):
        assert(isinstance(spec.symbol, str))
        assert(spec.symbol.startswith('kw_'))
        return cls(spec.symbol[3:])

    def __hash__(self) -> int:
        return hash((self.__class__, self.which))

    def __eq__(self, other):
        if not isinstance(other, self.__class__):
            return False
        return self.which == other.which

@cebnf('struct_or_union', list)
class CStructOrUnion(CEBNF):
    def __init__(self, which):
        self.which = which

    @classmethod
    def build(cls, value: UnitResult):
        assert(isinstance(value.symbol, str))
        assert(value.symbol.startswith('kw_'))
        return cls(value.symbol[3:])

    def __hash__(self) -> int:
        return hash((self.__class__, self.which))

    def __eq__(self, other):
        if not isinstance(other, self.__class__):
            return False
        return self.which == other.which

@cebnf('struct_or_union_specifier_detail', list)
class CStructOrUnionSpecifierDetail(CEBNF):
    def __init__(self, name, declarations):
        self.name = name
        self.declarations = declarations

    @classmethod
    def build(cls, value):
        vc = cls.convert(value)
        if isinstance(vc[0], CIdentifier):
            name = vc[0].name
            assert(isinstance(vc[1], CW))
            vc = vc[2:]
        else:
            name = None

        assert(vc[0] == '{')
        vc = vc[1:]
        declarations = []
        while True:
            assert(isinstance(vc[0], CW))
            if isinstance(vc[1], CStructDelcaration):
                declarations.append(vc[1])
                vc = vc[2:]
            else:
                assert(vc[0] == '}')
                break
        assert(len(vc) == 1)
        return cls(name, declarations)

    def __hash__(self) -> int:
        return hash((self.__class__, self.which))

    def __eq__(self, other):
        if not isinstance(other, self.__class__):
            return False
        return self.which == other.which

@cebnf('struct_or_union_specifier', list)
class CSpecifierStructOrUnion(CEBNF):
    def __init__(self, isstruct, name, declarations) -> None:
        self.isstruct = isstruct
        self.name = name
        self.declarations = declarations

    @classmethod
    def build(cls, value: List):
        assert(len(value) == 3)

        vc = cls.convert(value)
        assert(isinstance(vc[0], CStructOrUnion))
        isstruct = vc[0].which == 'struct'

        struct_or_union_specifier_detail = value[2]
        assert(isinstance(struct_or_union_specifier_detail, UnitResult))
        assert(struct_or_union_specifier_detail.symbol == 'struct_or_union_specifier_detail')
        assert(isinstance(struct_or_union_specifier_detail.value, list))
        items = struct_or_union_specifier_detail.value
        assert(len(items) >= 1)
        if isinstance(items[0], UnitResult):
            name = CIdentifier.expect(items[0]).name
            if len(items) == 1:
                rover = 1
            else:
                assert(isinstance(items[0], UnitResult))
                assert(items[0].symbol == 'w')
                rover = 2
        else:
            name = None
            rover = 0

        if rover < len(items):
            declarations = []
            assert(items[rover] == '{')
            rover += 1
            while rover+2 < len(items):
                assert(isinstance(items[rover], UnitResult))
                assert(items[rover].symbol == 'w')
                if items[rover+1] == '}':
                    rover += 2
                    break
                assert(isinstance(items[rover+1], UnitResult))
                assert(items[rover+1].symbol == 'struct_declaration')
                declarations.append(CStructDelcaration.build(items[rover+1]))
                rover += 2
            assert()
        else:
            declarations = None

        return cls(isstruct, name, declarations)

    def __hash__(self) -> int:
        return hash((self.__class__, self.isstruct, self.name, self.declarations))

    def __eq__(self, other):
        if not isinstance(other, self.__class__):
            return False

        return self.isstruct == other.isstruct and self.name == other.name and self.declarations == other.declarations

class CStructDelcaration(CEBNF):
    def __init__(self) -> None:
        pass

    @classmethod
    def build(cls, spec: UnitResult):
        raise NotImplemented

    def __hash__(self) -> int:
        raise NotImplemented

    def __eq__(self, value: object) -> bool:
        raise NotImplemented

class CSpecifierEnum(CEBNF):
    def __init__(self) -> None:
        pass

class CSpecifierTypedef(CEBNF):
    def __init__(self, name) -> None:
        self.name = name

    @classmethod
    def build(cls, spec: UnitResult):
        assert(spec.symbol == 'typedef_name')
        assert(isinstance(spec.value, UnitResult))
        assert(spec.value.symbol == 'dentifier')
        assert(isinstance(spec.value.value, str))
        return cls(spec.value.value)

    def __hash__(self) -> int:
        return hash((self.__class__, self.name))

    def __eq__(self, other):
        if not isinstance(other, self.__class__):
            return False
        return self.name == other.name

class CPointer(CEBNF):
    def __init__(self, qualitifiers, to) -> None:
        self.qualitifiers = qualitifiers
        self.to = to

    @classmethod
    def build(cls, spec: UnitResult, tail):
        assert(spec.symbol == 'pointer')
        assert(isinstance(spec.value, list))
        assert(len(spec.value) >= 1)
        assert(spec.value[0] == '*')

        qualifiers = set()
        for i, item in enumerate(spec.value[1:]):
            assert(isinstance(item, UnitResult))
            if item.symbol == 'w':
                pass
            elif item.symbol == 'type_qualifier':
                assert(isinstance(item.value, UnitResult))
                assert(isinstance(item.value.symbol, str))
                assert(item.value.symbol.startswith('kw_'))
                qualifiers.add(item.value.symbol[3:])
            elif item.symbol == 'pointer':
                assert(i == len(spec.value)-2)
                return cls.build(item, cls(qualifiers, tail))
        return cls(qualifiers, tail)

    def __hash__(self) -> int:
        return hash((self.__class__, self.qualitifiers, self.to))

    def __eq__(self, other):
        if not isinstance(other, self.__class__):
            return False
        return self.qualitifiers == other.qualitifiers and self.to == other.to

class CDeclarator(CEBNF):
    @classmethod
    def build(cls, spec: UnitResult, tail, storage_class_specifier):
        assert(spec.symbol == 'declarator')
        assert(isinstance(spec.value, list) and (len(spec.value) == 1 or len(spec.value) == 3))
        assert(isinstance(spec.value[0], UnitResult))
        if spec.value[0].symbol == 'pointer':
            tail = CPointer.build(spec.value[0], tail)
            innerpos = 1
        else:
            innerpos = 0

        item = spec.value[len(spec.value)-1]
        assert(isinstance(item, UnitResult))
        assert(item.symbol == 'declarator_tail')
        tail = CDeclaratorTail.build(item, tail)

        if spec.value[innerpos] == '(':
            # '(' declarator ')'
            assert(innerpos+2 < len(spec.value))
            assert(isinstance(spec.value[innerpos+1], UnitResult))
            assert(spec.value[innerpos+1].symbol == 'declarator')
            assert(spec.value[innerpos+2] == ')')
            return cls.build(spec.value[innerpos+1], tail, storage_class_specifier)
        else:
            # identifier
            return CTypeIdentifier.expect(spec.value[innerpos], tail, storage_class_specifier)
 
class CAbstract_Declarator(CEBNF):
    @classmethod
    def build(cls, spec: UnitResult, tail):
        assert(spec.symbol == 'abstract_declarator')
        assert(isinstance(spec.value, list) and (len(spec.value) == 1 or len(spec.value) == 2))
        assert(isinstance(spec.value[0], UnitResult))
        if spec.value[0].symbol == 'pointer':
            tail = CPointer.build(spec.value[0], tail)
            rover = 1
        else:
            rover = 0

        if rover < len(spec.value):
            item = spec.value[rover]
            assert(isinstance(item, UnitResult))
            assert(item.symbol == 'declarator_tail')
            tail = CDeclaratorTail.build(item, tail)
            rover += 1

        assert(rover >= len(spec.value))
        return tail

class CDeclaratorTail(CEBNF):

    @classmethod
    def build(cls, spec: UnitResult, tail):
        assert(spec.symbol == 'declarator_tail')
        assert(isinstance(spec.value, list))
        items = spec.value
        rover = len(items)
        while rover > 1:
            if items[rover-1] == ']':
                # array of <tail>
                assert(rover-3 >= 0)
                if items[rover-3] == '[':
                    # eg int[], same as int *
                    # '[' w ']'
                    assert(isinstance(items[rover-2], UnitResult))
                    assert(items[rover-2].symbol == 'w')
                    tail = CPointer(set(), tail)
                    rover -= 3
                else:
                    # '[' w constant_expression w ']'
                    assert(rover-5 >= 0)
                    assert(isinstance(items[rover-2], UnitResult))
                    assert(items[rover-2].symbol == 'w')
                    assert(isinstance(items[rover-3], UnitResult))
                    assert(items[rover-3].symbol == 'constant_expression')
                    assert(isinstance(items[rover-4], UnitResult))
                    assert(items[rover-4].symbol == 'w')
                    assert(items[rover-5] == '[')
                    raise NotImplemented
            elif items[rover-1] == ')':
                # function which returns a <tail>
                # "(" w parameter_type_list w ")"
                assert(rover-5 >= 0)
                assert(isinstance(items[rover-2], UnitResult))
                assert(items[rover-2].symbol == 'w')
                assert(isinstance(items[rover-3], UnitResult))
                assert(items[rover-3].symbol == 'parameter_type_list')
                assert(isinstance(items[rover-4], UnitResult))
                assert(items[rover-4].symbol == 'w')
                assert(items[rover-5] == '(')
                raise NotImplemented

            assert(rover > 0)
            assert(isinstance(items[rover-1], UnitResult))
            assert(items[rover-1].symbol == 'w')
            rover -= 1
        return tail

class CFunctionDefinitionSignature(CEBNF):
    def __init__(self, name) -> None:
        self.name = name

    @classmethod
    def build(cls, spec: UnitResult):
        assert(spec.symbol == 'function_definition_signature')
        assert(isinstance(spec.value, list) and len(spec.value) == 3)

        # list of <declaration_specifier w>
        assert(isinstance(spec.value[0].value, list))
        storeageclass = set()   # of 'auto', 'register', 'static', 'extern', and 'typedef'
        typequalifier = set()   # of 'const', and 'volatile'
        for item in spec.value[0].value:
            # Is the list right?
            assert(isinstance(item, list) and len(item) == 2)
            assert(isinstance(item[0], UnitResult) and item[0].symbol == 'declaration_specifier')
            assert(isinstance(item[1], UnitResult) and item[1].symbol == 'w')

            # does the declaration_specifier look right?
            assert(isinstance(item[0].value, UnitResult))
            if item[0].value.symbol == 'storage_class_specifier':
                scs = item[0].value
                assert(isinstance(scs.value, UnitResult) and scs.value.symbol is not None)
                storeageclass.add(scs.value.symbol[3:])
            elif item[0].value.symbol == 'type_specifier':
                ...
            elif item[0].value.symbol == 'type_qualifier':
                scs = item[0].value
                assert(isinstance(scs.value, UnitResult) and scs.value.symbol is not None)
                typequalifier.add(scs.value.symbol[3:])
            else:
                # we shouldn't get here
                assert(False);

    def __hash__(self) -> int:
        return hash((self.__class__, self.name))

    def __eq__(self, other):
        if not isinstance(other, self.__class__):
            return False
        return self.name == other.name
