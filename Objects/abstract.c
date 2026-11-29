/* Abstract Object Interface (many thanks to Jim Fulton) */

#include "Python.h"
#include "pycore_abstract.h"      // _PyIndex_Check()
#include "pycore_call.h"          // _PyObject_CallNoArgs()
#include "pycore_ceval.h"         // _Py_EnterRecursiveCallTstate()
#include "pycore_crossinterp.h"   // _Py_CallInInterpreter()
#include "pycore_genobject.h"     // _PyGen_FetchStopIterationValue()
#include "pycore_list.h"          // _PyList_AppendTakeRef()
#include "pycore_long.h"          // _PyLong_IsNegative()
#include "pycore_object.h"        // _Py_CheckSlotResult()
#include "pycore_pybuffer.h"      // _PyBuffer_ReleaseInInterpreterAndRawFree()
#include "pycore_pyerrors.h"      // _PyErr_Occurred()
#include "pycore_pystate.h"       // _PyThreadState_GET()
#include "pycore_tuple.h"         // _PyTuple_FromArraySteal()
#include "pycore_unionobject.h"   // _PyUnion_Check()
#include "pycore_interpframe.h"   // ReturnAction pieces()
#include "pycore_typeobject.h"    // _PyTypeSlot_nb_???() and _PyTypeSlot_nb_???_Inlineable()
#include "pycore_cor_tools.h"     // _PY_ENSURE_COSTACK_HEADROOM_FOR_FN?_?

#include <stddef.h>               // offsetof()


/* Shorthands to return certain errors */

static PyObject *
type_error(const char *msg, PyObject *obj)
{
    PyErr_Format(PyExc_TypeError, msg, Py_TYPE(obj)->tp_name);
    return NULL;
}

static PyObject *
null_error(void)
{
    PyThreadState *tstate = _PyThreadState_GET();
    if (!_PyErr_Occurred(tstate)) {
        _PyErr_SetString(tstate, PyExc_SystemError,
                         "null argument to internal routine");
    }
    return NULL;
}

#ifndef NDEBUG
    static inline bool checkimmediateslotresult(struct _PyInterpreterFrame *frame,
        struct _PyInterpreterFrame **inlined, PyObject *v, bool res,
        char const *op_name
    )
    {
        if (!inlined || *inlined == frame) {
            assert(_Py_CheckSlotResult(v, op_name, res));
        }
        return true;
    }

    #define CHECKIMMEDIATESLOTRESULT(frame, inlined, ob, res, op_name) checkimmediateslotresult(frame, inlined, ob, (bool)(res), op_name)
#else
    #define CHECKIMMEDIATESLOTRESULT(frame, inlined, ob, res, op_name) checkimmediateslotresult(frame, inlined, ob, res)
#endif

/* Operations on any object */

PyObject *
PyObject_Type(PyObject *o)
{
    PyObject *v;

    if (o == NULL) {
        return null_error();
    }

    v = (PyObject *)Py_TYPE(o);
    return Py_NewRef(v);
}

Py_ssize_t
_PyObject_Size_Inlineable(PyObject *o, struct _PyInterpreterFrame **inlined)
{
    if (o == NULL) {
        null_error();
        return -1;
    }

    PyTypeObject *tp = Py_TYPE(o);
    PySequenceMethods *m = tp->tp_as_sequence;
    if (m && m->sq_length) {
#ifndef NDEBUG
        struct _PyInterpreterFrame *frame = inlined ? *inlined : NULL;
#endif
        Py_ssize_t len;
        len = PyType_Call_sq_length_Inlineable(tp, o, inlined);
        assert(CHECKIMMEDIATESLOTRESULT(frame, inlined, o, len >= 0, "__len__"));
        return len;
    }

    return _PyMapping_Size_Inlineable(o, inlined);
}

Py_ssize_t
PyObject_Size(PyObject *o)
{
    return _PyObject_Size_Inlineable(o, NULL);
}

#undef PyObject_Length
#undef _PyObject_Length_Inlineable
Py_ssize_t
_PyObject_Length_Inlineable(PyObject *o, struct _PyInterpreterFrame **inlined)
{
    return _PyObject_Size_Inlineable(o, inlined);
}
Py_ssize_t
PyObject_Length(PyObject *o)
{
    return _PyObject_Length_Inlineable(o, NULL);
}
#define PyObject_Length PyObject_Size
#define _PyObject_Length_Inlineable _PyObject_Size_Inlineable

int
_PyObject_HasLen(PyObject *o) {
    return (Py_TYPE(o)->tp_as_sequence && Py_TYPE(o)->tp_as_sequence->sq_length) ||
        (Py_TYPE(o)->tp_as_mapping && Py_TYPE(o)->tp_as_mapping->mp_length);
}

/* The length hint function returns a non-negative value from o.__len__()
   or o.__length_hint__(). If those methods aren't found the defaultvalue is
   returned.  If one of the calls fails with an exception other than TypeError
   this function returns -1.
*/

Py_ssize_t
PyObject_LengthHint(PyObject *o, Py_ssize_t defaultvalue)
{
    PyObject *hint, *result;
    Py_ssize_t res;
    if (_PyObject_HasLen(o)) {
        res = PyObject_Length(o);
        if (res < 0) {
            PyThreadState *tstate = _PyThreadState_GET();
            assert(_PyErr_Occurred(tstate));
            if (!_PyErr_ExceptionMatches(tstate, PyExc_TypeError)) {
                return -1;
            }
            _PyErr_Clear(tstate);
        }
        else {
            return res;
        }
    }
    hint = _PyObject_LookupSpecial(o, &_Py_ID(__length_hint__));
    if (hint == NULL) {
        if (PyErr_Occurred()) {
            return -1;
        }
        return defaultvalue;
    }
    result = _PyObject_CallNoArgs(hint);
    Py_DECREF(hint);
    if (result == NULL) {
        PyThreadState *tstate = _PyThreadState_GET();
        if (_PyErr_ExceptionMatches(tstate, PyExc_TypeError)) {
            _PyErr_Clear(tstate);
            return defaultvalue;
        }
        return -1;
    }
    else if (result == Py_NotImplemented) {
        Py_DECREF(result);
        return defaultvalue;
    }
    if (!PyLong_Check(result)) {
        PyErr_Format(PyExc_TypeError, "__length_hint__ must be an integer, not %.100s",
            Py_TYPE(result)->tp_name);
        Py_DECREF(result);
        return -1;
    }
    res = PyLong_AsSsize_t(result);
    Py_DECREF(result);
    if (res < 0 && PyErr_Occurred()) {
        return -1;
    }
    if (res < 0) {
        PyErr_Format(PyExc_ValueError, "__length_hint__() should return >= 0");
        return -1;
    }
    return res;
}

PyObject *
_PyObject_GetItem_Inlineable(PyObject *o, PyObject *key, struct _PyInterpreterFrame **inlined)
{
    if (o == NULL || key == NULL) {
        return null_error();
    }

    PyTypeObject *tp = Py_TYPE(o);
    PyMappingMethods *m = tp->tp_as_mapping;
    if (m && m->mp_subscript) {
#ifndef NDEBUG
        struct _PyInterpreterFrame *frame = inlined ? *inlined : NULL;
#endif
        PyObject *item;
        item = PyType_Call_mp_subscript_Inlineable(tp, o, key, inlined);
        assert(CHECKIMMEDIATESLOTRESULT(frame, inlined, o, item, "__getitem__"));
        return item;
    }

    PySequenceMethods *ms = Py_TYPE(o)->tp_as_sequence;
    if (ms && ms->sq_item) {
        if (_PyIndex_Check(key)) {
            Py_ssize_t key_value;
            key_value = PyNumber_AsSsize_t(key, PyExc_IndexError);
            if (key_value == -1 && PyErr_Occurred())
                return NULL;
            return PySequence_GetItem(o, key_value);
        }
        else {
            return type_error("sequence index must "
                              "be integer, not '%.200s'", key);
        }
    }

    if (PyType_Check(o)) {
        PyObject *meth, *result;

        // Special case type[int], but disallow other types so str[int] fails
        if ((PyTypeObject*)o == &PyType_Type) {
            return Py_GenericAlias(o, key);
        }

        if (PyObject_GetOptionalAttr(o, &_Py_ID(__class_getitem__), &meth) < 0) {
            return NULL;
        }
        if (meth && meth != Py_None) {
            result = PyObject_CallOneArg_Inlineable(meth, key, inlined);
            Py_DECREF(meth);
            return result;
        }
        Py_XDECREF(meth);
        PyErr_Format(PyExc_TypeError, "type '%.200s' is not subscriptable",
                     ((PyTypeObject *)o)->tp_name);
        return NULL;
    }

    return type_error("'%.200s' object is not subscriptable", o);
}

PyObject *
PyObject_GetItem(PyObject *o, PyObject *key)
{
    return _PyObject_GetItem_Inlineable(o, key, NULL);
}

int
PyMapping_GetOptionalItem(PyObject *obj, PyObject *key, PyObject **result)
{
    if (PyDict_CheckExact(obj)) {
        return PyDict_GetItemRef(obj, key, result);
    }

    *result = PyObject_GetItem(obj, key);
    if (*result) {
        return 1;
    }
    assert(PyErr_Occurred());
    if (!PyErr_ExceptionMatches(PyExc_KeyError)) {
        return -1;
    }
    PyErr_Clear();
    return 0;
}

RETURNACTION_STDCLASSDECLARATION(PyObject_SetItem_Inlineable)

struct PyObject_SetItem_Inlineable_State {
    ReturnAction_State base;
    PyObject *o;
    PyObject *key;
    PyObject *value;
};

static void PyObject_SetItem_Inlineable_WrappedInit(PyObject_SetItem_Inlineable_State *wrapped, PyObject_SetItem_Inlineable_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->o = Py_NewRef(state->o);
    wrapped->key = Py_NewRef(state->key);
    wrapped->value = Py_XNewRef(state->value);
}

static void PyObject_SetItem_Inlineable_WrappedDtor(PyObject_SetItem_Inlineable_State *wrapped){
    Py_DECREF(wrapped->o);
    Py_DECREF(wrapped->key);
    Py_XDECREF(wrapped->value);
}

RETURNACTION_STEPDEFINITION(PyObject_SetItem_Inlineable, 1)
    if (state->o == NULL || state->key == NULL || state->value == NULL) {
        null_error();
        return NULL;
    }

    PyMappingMethods *m = Py_TYPE(state->o)->tp_as_mapping;
    if (m && m->mp_ass_subscript) {
        int res = PyType_Call_mp_ass_subscript_Inlineable(Py_TYPE(state->o), state->o, state->key, state->value, inlined);
        RETURNACTION_CHECKINLINED(1, res = (int)(Py_ssize_t)result;)
        assert(_Py_CheckSlotResult(state->o, "__setitem__", res >= 0));
        if (res){
            return NULL;
        }
        Py_RETURN_NONE;
    }

    if (Py_TYPE(state->o)->tp_as_sequence) {
        if (_PyIndex_Check(state->key)) {
            Py_ssize_t key_value;
            key_value = PyNumber_AsSsize_t(state->key, PyExc_IndexError);
            if (key_value == -1 && PyErr_Occurred())
                return NULL;
            if (PySequence_SetItem(state->o, key_value, state->value)){
                return NULL;
            }
            Py_RETURN_NONE;
        }
        else if (Py_TYPE(state->o)->tp_as_sequence->sq_ass_item) {
            type_error("sequence index must be "
                       "integer, not '%.200s'", state->key);
            return NULL;
        }
    }

    type_error("'%.200s' object does not support item assignment", state->o);
    return NULL;
}

PyObject *
PyObject_SetItem_Inlineable(PyObject *o, PyObject *key, PyObject *value, struct _PyInterpreterFrame **inlined)
{
    PyObject_SetItem_Inlineable_State state = {
        .base.step = 0,
        .o = o,
        .key = key,
        .value = value,
    };
    return PyObject_SetItem_Inlineable_Step(&state, NULL, inlined);
}


int
PyObject_SetItem(PyObject *o, PyObject *key, PyObject *value)
{
    PyObject *result = PyObject_SetItem_Inlineable(o, key, value, NULL);
    if (!result){
        return -1;
    }
    Py_DECREF(result);
    return 0;
}

RETURNACTION_STDCLASSDECLARATION(PyObject_DelItem_Inlineable)

struct PyObject_DelItem_Inlineable_State {
    ReturnAction_State base;
    PyObject *o;
    PyObject *key;
};

static void PyObject_DelItem_Inlineable_WrappedInit(PyObject_DelItem_Inlineable_State *wrapped, PyObject_DelItem_Inlineable_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->o = Py_NewRef(state->o);
    wrapped->key = Py_NewRef(state->key);
}

static void PyObject_DelItem_Inlineable_WrappedDtor(PyObject_DelItem_Inlineable_State *wrapped){
    Py_DECREF(wrapped->o);
    Py_DECREF(wrapped->key);
}

RETURNACTION_STEPDEFINITION(PyObject_DelItem_Inlineable, 1)
    if (state->o == NULL || state->key == NULL) {
        null_error();
        return NULL;
    }

    PyMappingMethods *m = Py_TYPE(state->o)->tp_as_mapping;
    if (m && m->mp_ass_subscript) {
        int res = PyType_Call_mp_ass_subscript_Inlineable(Py_TYPE(state->o), state->o, state->key, (PyObject*)NULL, inlined);
        RETURNACTION_CHECKINLINED(1, res = (int)(Py_ssize_t)result;)
        assert(_Py_CheckSlotResult(state->o, "__delitem__", res >= 0));
        if (res){
            return NULL;
        }
        Py_RETURN_NONE;
    }

    if (Py_TYPE(state->o)->tp_as_sequence) {
        if (_PyIndex_Check(state->key)) {
            Py_ssize_t key_value;
            key_value = PyNumber_AsSsize_t(state->key, PyExc_IndexError);
            if (key_value == -1 && PyErr_Occurred())
                return NULL;
            if (PySequence_DelItem(state->o, key_value)){
                return NULL;
            }
            Py_RETURN_NONE;
        }
        else if (Py_TYPE(state->o)->tp_as_sequence->sq_ass_item) {
            type_error("sequence index must be "
                       "integer, not '%.200s'", state->key);
            return NULL;
        }
    }

    type_error("'%.200s' object does not support item deletion", state->o);
    return NULL;
}

PyObject *
PyObject_DelItem_Inlineable(PyObject *o, PyObject *key, struct _PyInterpreterFrame **inlined)
{
    PyObject_DelItem_Inlineable_State state = {
        .base.step = 0,
        .o = o,
        .key = key,
    };
    return PyObject_DelItem_Inlineable_Step(&state, NULL, inlined);
}

int
PyObject_DelItem(PyObject *o, PyObject *key)
{
    PyObject *res = PyObject_DelItem_Inlineable(o, key, NULL);
    if (res){
        Py_DECREF(res);
        return 0;
    }
    return -1;
}

int
PyObject_DelItemString(PyObject *o, const char *key)
{
    PyObject *okey;
    int ret;

    if (o == NULL || key == NULL) {
        null_error();
        return -1;
    }
    okey = PyUnicode_FromString(key);
    if (okey == NULL)
        return -1;
    ret = PyObject_DelItem(o, okey);
    Py_DECREF(okey);
    return ret;
}


/* Return 1 if the getbuffer function is available, otherwise return 0. */
int
PyObject_CheckBuffer(PyObject *obj)
{
    PyBufferProcs *tp_as_buffer = Py_TYPE(obj)->tp_as_buffer;
    return (tp_as_buffer != NULL && tp_as_buffer->bf_getbuffer != NULL);
}

// Old buffer protocols (deprecated, abi only)

/* Checks whether an arbitrary object supports the (character, single segment)
   buffer interface.

   Returns 1 on success, 0 on failure.

   We release the buffer right after use of this function which could
   cause issues later on.  Don't use these functions in new code.
 */
PyAPI_FUNC(int) /* abi_only */
PyObject_CheckReadBuffer(PyObject *obj)
{
    PyBufferProcs *pb = Py_TYPE(obj)->tp_as_buffer;
    Py_buffer view;

    if (pb == NULL ||
        pb->bf_getbuffer == NULL)
        return 0;
    if (PyType_Call_bf_getbuffer(Py_TYPE(obj), obj, &view, PyBUF_SIMPLE) == -1) {
        PyErr_Clear();
        return 0;
    }
    PyBuffer_Release(&view);
    return 1;
}

static int
as_read_buffer(PyObject *obj, const void **buffer, Py_ssize_t *buffer_len)
{
    Py_buffer view;

    if (obj == NULL || buffer == NULL || buffer_len == NULL) {
        null_error();
        return -1;
    }
    if (PyObject_GetBuffer(obj, &view, PyBUF_SIMPLE) != 0)
        return -1;

    *buffer = view.buf;
    *buffer_len = view.len;
    PyBuffer_Release(&view);
    return 0;
}

/* Takes an arbitrary object which must support the (character, single segment)
   buffer interface and returns a pointer to a read-only memory location
   usable as character based input for subsequent processing.

   Return 0 on success.  buffer and buffer_len are only set in case no error
   occurs. Otherwise, -1 is returned and an exception set. */
PyAPI_FUNC(int) /* abi_only */
PyObject_AsCharBuffer(PyObject *obj,
                      const char **buffer,
                      Py_ssize_t *buffer_len)
{
    return as_read_buffer(obj, (const void **)buffer, buffer_len);
}

/* Same as PyObject_AsCharBuffer() except that this API expects (readable,
   single segment) buffer interface and returns a pointer to a read-only memory
   location which can contain arbitrary data.

   0 is returned on success.  buffer and buffer_len are only set in case no
   error occurs.  Otherwise, -1 is returned and an exception set. */
PyAPI_FUNC(int) /* abi_only */
PyObject_AsReadBuffer(PyObject *obj,
                      const void **buffer,
                      Py_ssize_t *buffer_len)
{
    return as_read_buffer(obj, buffer, buffer_len);
}

/* Takes an arbitrary object which must support the (writable, single segment)
   buffer interface and returns a pointer to a writable memory location in
   buffer of size 'buffer_len'.

   Return 0 on success.  buffer and buffer_len are only set in case no error
   occurs. Otherwise, -1 is returned and an exception set. */
PyAPI_FUNC(int) /* abi_only */
PyObject_AsWriteBuffer(PyObject *obj,
                       void **buffer,
                       Py_ssize_t *buffer_len)
{
    PyBufferProcs *pb;
    Py_buffer view;

    if (obj == NULL || buffer == NULL || buffer_len == NULL) {
        null_error();
        return -1;
    }
    pb = Py_TYPE(obj)->tp_as_buffer;
    if (pb == NULL ||
        pb->bf_getbuffer == NULL ||
        (PyType_Call_bf_getbuffer(Py_TYPE(obj), obj, &view, PyBUF_WRITABLE) != 0)) {
        PyErr_SetString(PyExc_TypeError,
                        "expected a writable bytes-like object");
        return -1;
    }

    *buffer = view.buf;
    *buffer_len = view.len;
    PyBuffer_Release(&view);
    return 0;
}

/* Buffer C-API for Python 3.0 */

int
PyObject_GetBuffer(PyObject *obj, Py_buffer *view, int flags)
{
    if (flags != PyBUF_SIMPLE) {  /* fast path */
        if (flags == PyBUF_READ || flags == PyBUF_WRITE) {
            PyErr_BadInternalCall();
            return -1;
        }
    }
    PyBufferProcs *pb = Py_TYPE(obj)->tp_as_buffer;

    if (pb == NULL || pb->bf_getbuffer == NULL) {
        PyErr_Format(PyExc_TypeError,
                     "a bytes-like object is required, not '%.100s'",
                     Py_TYPE(obj)->tp_name);
        return -1;
    }
    int res = PyType_Call_bf_getbuffer(Py_TYPE(obj), obj, view, flags);
    assert(_Py_CheckSlotResult(obj, "getbuffer", res >= 0));
    return res;
}

static int
_IsFortranContiguous(const Py_buffer *view)
{
    Py_ssize_t sd, dim;
    int i;

    /* 1) len = product(shape) * itemsize
       2) itemsize > 0
       3) len = 0 <==> exists i: shape[i] = 0 */
    if (view->len == 0) return 1;
    if (view->strides == NULL) {  /* C-contiguous by definition */
        /* Trivially F-contiguous */
        if (view->ndim <= 1) return 1;

        /* ndim > 1 implies shape != NULL */
        assert(view->shape != NULL);

        /* Effectively 1-d */
        sd = 0;
        for (i=0; i<view->ndim; i++) {
            if (view->shape[i] > 1) sd += 1;
        }
        return sd <= 1;
    }

    /* strides != NULL implies both of these */
    assert(view->ndim > 0);
    assert(view->shape != NULL);

    sd = view->itemsize;
    for (i=0; i<view->ndim; i++) {
        dim = view->shape[i];
        if (dim > 1 && view->strides[i] != sd) {
            return 0;
        }
        sd *= dim;
    }
    return 1;
}

static int
_IsCContiguous(const Py_buffer *view)
{
    Py_ssize_t sd, dim;
    int i;

    /* 1) len = product(shape) * itemsize
       2) itemsize > 0
       3) len = 0 <==> exists i: shape[i] = 0 */
    if (view->len == 0) return 1;
    if (view->strides == NULL) return 1; /* C-contiguous by definition */

    /* strides != NULL implies both of these */
    assert(view->ndim > 0);
    assert(view->shape != NULL);

    sd = view->itemsize;
    for (i=view->ndim-1; i>=0; i--) {
        dim = view->shape[i];
        if (dim > 1 && view->strides[i] != sd) {
            return 0;
        }
        sd *= dim;
    }
    return 1;
}

int
PyBuffer_IsContiguous(const Py_buffer *view, char order)
{

    if (view->suboffsets != NULL) return 0;

    if (order == 'C')
        return _IsCContiguous(view);
    else if (order == 'F')
        return _IsFortranContiguous(view);
    else if (order == 'A')
        return (_IsCContiguous(view) || _IsFortranContiguous(view));
    return 0;
}


void*
PyBuffer_GetPointer(const Py_buffer *view, const Py_ssize_t *indices)
{
    char* pointer;
    int i;
    pointer = (char *)view->buf;
    for (i = 0; i < view->ndim; i++) {
        pointer += view->strides[i]*indices[i];
        if ((view->suboffsets != NULL) && (view->suboffsets[i] >= 0)) {
            pointer = *((char**)pointer) + view->suboffsets[i];
        }
    }
    return (void*)pointer;
}


static void
_Py_add_one_to_index_F(int nd, Py_ssize_t *index, const Py_ssize_t *shape)
{
    int k;

    for (k=0; k<nd; k++) {
        if (index[k] < shape[k]-1) {
            index[k]++;
            break;
        }
        else {
            index[k] = 0;
        }
    }
}

static void
_Py_add_one_to_index_C(int nd, Py_ssize_t *index, const Py_ssize_t *shape)
{
    int k;

    for (k=nd-1; k>=0; k--) {
        if (index[k] < shape[k]-1) {
            index[k]++;
            break;
        }
        else {
            index[k] = 0;
        }
    }
}

Py_ssize_t
PyBuffer_SizeFromFormat(const char *format)
{
    PyObject *calcsize = NULL;
    PyObject *res = NULL;
    PyObject *fmt = NULL;
    Py_ssize_t itemsize = -1;

    calcsize = PyImport_ImportModuleAttrString("struct", "calcsize");
    if (calcsize == NULL) {
        goto done;
    }

    fmt = PyUnicode_FromString(format);
    if (fmt == NULL) {
        goto done;
    }

    res = PyObject_CallFunctionObjArgs(calcsize, fmt, NULL);
    if (res == NULL) {
        goto done;
    }

    itemsize = PyLong_AsSsize_t(res);
    if (itemsize < 0) {
        goto done;
    }

done:
    Py_XDECREF(calcsize);
    Py_XDECREF(fmt);
    Py_XDECREF(res);
    return itemsize;
}

int
PyBuffer_FromContiguous(const Py_buffer *view, const void *buf, Py_ssize_t len, char fort)
{
    int k;
    void (*addone)(int, Py_ssize_t *, const Py_ssize_t *);
    Py_ssize_t *indices, elements;
    char *ptr;
    const char *src;

    if (len > view->len) {
        len = view->len;
    }

    if (PyBuffer_IsContiguous(view, fort)) {
        /* simplest copy is all that is needed */
        memcpy(view->buf, buf, len);
        return 0;
    }

    /* Otherwise a more elaborate scheme is needed */

    /* view->ndim <= 64 */
    indices = (Py_ssize_t *)PyMem_Malloc(sizeof(Py_ssize_t)*(view->ndim));
    if (indices == NULL) {
        PyErr_NoMemory();
        return -1;
    }
    for (k=0; k<view->ndim;k++) {
        indices[k] = 0;
    }

    if (fort == 'F') {
        addone = _Py_add_one_to_index_F;
    }
    else {
        addone = _Py_add_one_to_index_C;
    }
    src = buf;
    /* XXX : This is not going to be the fastest code in the world
             several optimizations are possible.
     */
    elements = len / view->itemsize;
    while (elements--) {
        ptr = PyBuffer_GetPointer(view, indices);
        memcpy(ptr, src, view->itemsize);
        src += view->itemsize;
        addone(view->ndim, indices, view->shape);
    }

    PyMem_Free(indices);
    return 0;
}

int PyObject_CopyData(PyObject *dest, PyObject *src)
{
    Py_buffer view_dest, view_src;
    int k;
    Py_ssize_t *indices, elements;
    char *dptr, *sptr;

    if (!PyObject_CheckBuffer(dest) ||
        !PyObject_CheckBuffer(src)) {
        PyErr_SetString(PyExc_TypeError,
                        "both destination and source must be "\
                        "bytes-like objects");
        return -1;
    }

    if (PyObject_GetBuffer(dest, &view_dest, PyBUF_FULL) != 0) return -1;
    if (PyObject_GetBuffer(src, &view_src, PyBUF_FULL_RO) != 0) {
        PyBuffer_Release(&view_dest);
        return -1;
    }

    if (view_dest.len < view_src.len) {
        PyErr_SetString(PyExc_BufferError,
                        "destination is too small to receive data from source");
        PyBuffer_Release(&view_dest);
        PyBuffer_Release(&view_src);
        return -1;
    }

    if ((PyBuffer_IsContiguous(&view_dest, 'C') &&
         PyBuffer_IsContiguous(&view_src, 'C')) ||
        (PyBuffer_IsContiguous(&view_dest, 'F') &&
         PyBuffer_IsContiguous(&view_src, 'F'))) {
        /* simplest copy is all that is needed */
        memcpy(view_dest.buf, view_src.buf, view_src.len);
        PyBuffer_Release(&view_dest);
        PyBuffer_Release(&view_src);
        return 0;
    }

    /* Otherwise a more elaborate copy scheme is needed */

    /* XXX(nnorwitz): need to check for overflow! */
    indices = (Py_ssize_t *)PyMem_Malloc(sizeof(Py_ssize_t)*view_src.ndim);
    if (indices == NULL) {
        PyErr_NoMemory();
        PyBuffer_Release(&view_dest);
        PyBuffer_Release(&view_src);
        return -1;
    }
    for (k=0; k<view_src.ndim;k++) {
        indices[k] = 0;
    }
    elements = 1;
    for (k=0; k<view_src.ndim; k++) {
        /* XXX(nnorwitz): can this overflow? */
        elements *= view_src.shape[k];
    }
    while (elements--) {
        _Py_add_one_to_index_C(view_src.ndim, indices, view_src.shape);
        dptr = PyBuffer_GetPointer(&view_dest, indices);
        sptr = PyBuffer_GetPointer(&view_src, indices);
        memcpy(dptr, sptr, view_src.itemsize);
    }
    PyMem_Free(indices);
    PyBuffer_Release(&view_dest);
    PyBuffer_Release(&view_src);
    return 0;
}

void
PyBuffer_FillContiguousStrides(int nd, Py_ssize_t *shape,
                               Py_ssize_t *strides, int itemsize,
                               char fort)
{
    int k;
    Py_ssize_t sd;

    sd = itemsize;
    if (fort == 'F') {
        for (k=0; k<nd; k++) {
            strides[k] = sd;
            sd *= shape[k];
        }
    }
    else {
        for (k=nd-1; k>=0; k--) {
            strides[k] = sd;
            sd *= shape[k];
        }
    }
    return;
}

int
PyBuffer_FillInfo(Py_buffer *view, PyObject *obj, void *buf, Py_ssize_t len,
                  int readonly, int flags)
{
    if (view == NULL) {
        PyErr_SetString(PyExc_BufferError,
                        "PyBuffer_FillInfo: view==NULL argument is obsolete");
        return -1;
    }

    if (flags != PyBUF_SIMPLE) {  /* fast path */
        if (flags == PyBUF_READ || flags == PyBUF_WRITE) {
            PyErr_BadInternalCall();
            return -1;
        }
        if (((flags & PyBUF_WRITABLE) == PyBUF_WRITABLE) &&
            (readonly == 1)) {
            PyErr_SetString(PyExc_BufferError,
                            "Object is not writable.");
            return -1;
        }
    }

    view->obj = Py_XNewRef(obj);
    view->buf = buf;
    view->len = len;
    view->readonly = readonly;
    view->itemsize = 1;
    view->format = NULL;
    if ((flags & PyBUF_FORMAT) == PyBUF_FORMAT)
        view->format = "B";
    view->ndim = 1;
    view->shape = NULL;
    if ((flags & PyBUF_ND) == PyBUF_ND)
        view->shape = &(view->len);
    view->strides = NULL;
    if ((flags & PyBUF_STRIDES) == PyBUF_STRIDES)
        view->strides = &(view->itemsize);
    view->suboffsets = NULL;
    view->internal = NULL;
    return 0;
}

void
PyBuffer_Release(Py_buffer *view)
{
    PyObject *obj = view->obj;
    PyBufferProcs *pb;
    if (obj == NULL)
        return;
    pb = Py_TYPE(obj)->tp_as_buffer;
    if (pb && pb->bf_releasebuffer) {
        PyType_Call_bf_releasebuffer(Py_TYPE(obj), obj, view);
    }
    view->obj = NULL;
    Py_DECREF(obj);
}

static int
_buffer_release_call(void *arg)
{
    PyBuffer_Release((Py_buffer *)arg);
    return 0;
}

int
_PyBuffer_ReleaseInInterpreter(PyInterpreterState *interp,
                               Py_buffer *view)
{
    return _Py_CallInInterpreter(interp, _buffer_release_call, view);
}

int
_PyBuffer_ReleaseInInterpreterAndRawFree(PyInterpreterState *interp,
                                         Py_buffer *view)
{
    return _Py_CallInInterpreterAndRawFree(interp, _buffer_release_call, view);
}

RETURNACTION_STDCLASSDECLARATION(PyObject_Format_Inlineable)

struct PyObject_Format_Inlineable_State {
    ReturnAction_State base;
    PyObject *obj;
    PyObject *format_spec;
};

static void PyObject_Format_Inlineable_WrappedInit(PyObject_Format_Inlineable_State *wrapped, PyObject_Format_Inlineable_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->obj = Py_NewRef(state->obj);
    wrapped->format_spec = Py_XNewRef(state->format_spec);
}

static void PyObject_Format_Inlineable_WrappedDtor(PyObject_Format_Inlineable_State *wrapped){
    Py_DECREF(wrapped->obj);
    Py_XDECREF(wrapped->format_spec);
}

RETURNACTION_STEPDEFINITION(PyObject_Format_Inlineable, 1)
    PyObject *meth;
    PyObject *empty = NULL;

    if (state->format_spec != NULL && !PyUnicode_Check(state->format_spec)) {
        PyErr_Format(PyExc_SystemError,
                     "Format specifier must be a string, not %.200s",
                     Py_TYPE(state->format_spec)->tp_name);
        return NULL;
    }

    /* Fast path for common types. */
    if (state->format_spec == NULL || PyUnicode_GET_LENGTH(state->format_spec) == 0) {
        if (PyUnicode_CheckExact(state->obj)) {
            return Py_NewRef(state->obj);
        }
        if (PyLong_CheckExact(state->obj)) {
            return PyObject_Str_Inlineable(state->obj, inlined);
        }
    }

    /* Find the (unbound!) __format__ method */
    meth = _PyObject_LookupSpecial(state->obj, &_Py_ID(__format__));
    if (meth == NULL) {
        PyThreadState *tstate = _PyThreadState_GET();
        if (!_PyErr_Occurred(tstate)) {
            _PyErr_Format(tstate, PyExc_TypeError,
                          "Type %.100s doesn't define __format__",
                          Py_TYPE(state->obj)->tp_name);
        }
        goto done;
    }

    /* If no format_spec is provided, use an empty string */
    PyObject *format_spec;
    if (state->format_spec == NULL) {
        empty = Py_GetConstant(Py_CONSTANT_EMPTY_STR);
        format_spec = empty;
    } else {
        format_spec = state->format_spec;
    }

    /* And call it. */
    result = PyObject_CallOneArg_Inlineable(meth, format_spec, inlined);
    Py_DECREF(meth);
    Py_XDECREF(empty);
    RETURNACTION_CHECKINLINED(1)

    if (result && !PyUnicode_Check(result)) {
        PyErr_Format(PyExc_TypeError,
                     "__format__ must return a str, not %.200s",
                     Py_TYPE(result)->tp_name);
        Py_SETREF(result, NULL);
        goto done;
    }

done:
    return result;
}

PyObject *
PyObject_Format_Inlineable(PyObject *obj, PyObject *format_spec, struct _PyInterpreterFrame **inlined)
{
    PyObject_Format_Inlineable_State state = {
        .base.step = 0,
        .obj = obj,
        .format_spec = format_spec,
    };
    return PyObject_Format_Inlineable_Step(&state, NULL, inlined);
}

PyObject *
PyObject_Format(PyObject *obj, PyObject *format_spec)
{
    return PyObject_Format_Inlineable(obj, format_spec, NULL);
}


/* Operations on numbers */

int
PyNumber_Check(PyObject *o)
{
    if (o == NULL)
        return 0;
    PyNumberMethods *nb = Py_TYPE(o)->tp_as_number;
    return nb && (nb->nb_index || nb->nb_int || nb->nb_float || PyComplex_Check(o));
}

/* Binary operators */

#define NB_SLOT(x) offsetof(PyNumberMethods, x)

typedef struct {
    ptrdiff_t slot;
    ptrdiff_t slot_inlineable;
    int (*call_inlineable)(PyTypeObject *tp, PyObject *, struct _PyInterpreterFrame **);
} InquirySlotDetails;
typedef struct {
    ptrdiff_t slot;
    ptrdiff_t slot_inlineable;
    PyObject * (*call_inlineable)(PyTypeObject *tp, PyObject *, struct _PyInterpreterFrame **);
} UnarySlotDetails;
typedef struct {
    ptrdiff_t slot;
    ptrdiff_t slot_inlineable;
    PyObject * (*call_inlineable)(PyTypeObject *tp, PyObject *, PyObject *, struct _PyInterpreterFrame **);
} BinarySlotDetails;
typedef struct {
    ptrdiff_t slot;
    ptrdiff_t slot_inlineable;
    PyObject * (*call_inlineable)(PyTypeObject *tp, PyObject *, PyObject *, PyObject *, struct _PyInterpreterFrame **);
} TernarySlotDetails;

static inline binaryfunc
Nb_BinOp(PyTypeObject *tp, BinarySlotDetails const *slot)
{
    return *(binaryfunc*)((char*)tp->tp_as_number + slot->slot);
}

static inline ternaryfunc
Nb_TernOp(PyTypeObject *tp, TernarySlotDetails const *slot)
{
    return *(ternaryfunc*)((char*)tp->tp_as_number + slot->slot);
}

#define NB_DEFINE_INQSLOTDETAILS(slot) \
    static InquirySlotDetails SlotDetails_nb_##slot = {NB_SLOT(nb_##slot), NB_SLOT(nb_##slot##_inlineable), PyType_Call_nb_##slot##_Inlineable,};
#define NB_DEFINE_UNSLOTDETAILS(slot) \
    static UnarySlotDetails SlotDetails_nb_##slot = {NB_SLOT(nb_##slot), NB_SLOT(nb_##slot##_inlineable), PyType_Call_nb_##slot##_Inlineable,};
#define NB_DEFINE_BINSLOTDETAILS(slot) \
    static BinarySlotDetails SlotDetails_nb_##slot = {NB_SLOT(nb_##slot), NB_SLOT(nb_##slot##_inlineable), PyType_Call_nb_##slot##_Inlineable,};
#define NB_DEFINE_TERNSLOTDETAILS(slot) \
    static TernarySlotDetails SlotDetails_nb_##slot = {NB_SLOT(nb_##slot), NB_SLOT(nb_##slot##_inlineable), PyType_Call_nb_##slot##_Inlineable,};

NB_DEFINE_BINSLOTDETAILS(add)
NB_DEFINE_BINSLOTDETAILS(subtract)
NB_DEFINE_BINSLOTDETAILS(multiply)
NB_DEFINE_BINSLOTDETAILS(remainder)
NB_DEFINE_BINSLOTDETAILS(divmod)
NB_DEFINE_TERNSLOTDETAILS(power)
//NB_DEFINE_UNSLOTDETAILS(negative)
//NB_DEFINE_UNSLOTDETAILS(positive)
//NB_DEFINE_UNSLOTDETAILS(absolute)
//NB_DEFINE_INQSLOTDETAILS(bool)
//NB_DEFINE_UNSLOTDETAILS(invert)
NB_DEFINE_BINSLOTDETAILS(lshift)
NB_DEFINE_BINSLOTDETAILS(rshift)
NB_DEFINE_BINSLOTDETAILS(and)
NB_DEFINE_BINSLOTDETAILS(xor)
NB_DEFINE_BINSLOTDETAILS(or)
//NB_DEFINE_UNSLOTDETAILS(int)
//NB_DEFINE_UNSLOTDETAILS(float)
NB_DEFINE_BINSLOTDETAILS(inplace_add)
NB_DEFINE_BINSLOTDETAILS(inplace_subtract)
NB_DEFINE_BINSLOTDETAILS(inplace_multiply)
NB_DEFINE_BINSLOTDETAILS(inplace_remainder)
NB_DEFINE_TERNSLOTDETAILS(inplace_power)
NB_DEFINE_BINSLOTDETAILS(inplace_lshift)
NB_DEFINE_BINSLOTDETAILS(inplace_rshift)
NB_DEFINE_BINSLOTDETAILS(inplace_and)
NB_DEFINE_BINSLOTDETAILS(inplace_xor)
NB_DEFINE_BINSLOTDETAILS(inplace_or)
NB_DEFINE_BINSLOTDETAILS(floor_divide)
NB_DEFINE_BINSLOTDETAILS(true_divide)
NB_DEFINE_BINSLOTDETAILS(inplace_floor_divide)
NB_DEFINE_BINSLOTDETAILS(inplace_true_divide)
//NB_DEFINE_UNSLOTDETAILS(index)
NB_DEFINE_BINSLOTDETAILS(matrix_multiply)
NB_DEFINE_BINSLOTDETAILS(inplace_matrix_multiply)

static inline PyObject *
Call_BinOp(
    PyObject *focus,
    BinarySlotDetails const *op_slot,
    PyObject *v,
    PyObject *w,
    struct _PyInterpreterFrame **inlined
){
    PyTypeObject *tp = Py_TYPE(focus);
    return op_slot->call_inlineable(tp, v, w, inlined);
}

static inline PyObject *
Call_TernOp(
    PyObject *focus,
    TernarySlotDetails const *op_slot,
    PyObject *v,
    PyObject *w,
    PyObject *z,
    struct _PyInterpreterFrame **inlined
){
    PyTypeObject *tp = Py_TYPE(focus);
    return op_slot->call_inlineable(tp, v, w, z, inlined);
}

/*
  Calling scheme used for binary operations:

  Order operations are tried until either a valid result or error:
    w.op(v,w)[*], v.op(v,w), w.op(v,w)

  [*] only when Py_TYPE(v) != Py_TYPE(w) && Py_TYPE(w) is a subclass of
      Py_TYPE(v)
 */

RETURNACTION_STDCLASSDECLARATION(binary_op1)

struct binary_op1_State {
    ReturnAction_State base;
    PyObject *v;
    PyObject *w;
    BinarySlotDetails const *op_slot;
#ifndef NDEBUG
    const char *op_name;
#endif
    bool switched;
    PyObject *second;
};

static void binary_op1_WrappedInit(binary_op1_State *wrapped, binary_op1_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->v = Py_NewRef(state->v);
    wrapped->w = Py_NewRef(state->w);
    wrapped->op_slot = state->op_slot;
#ifndef NDEBUG
    wrapped->op_name = state->op_name;
#endif
    wrapped->switched = state->switched;
    wrapped->second = state->second;
}

static void binary_op1_WrappedDtor(binary_op1_State *wrapped){
    Py_DECREF(wrapped->v);
    Py_DECREF(wrapped->w);
}

RETURNACTION_STEPDEFINITION(binary_op1, 1)

    binaryfunc slotv;
    PyTypeObject *tpv = Py_TYPE(state->v);
    if (tpv->tp_as_number != NULL) {
        slotv = Nb_BinOp(tpv, state->op_slot);
    }
    else {
        slotv = NULL;
    }

    binaryfunc slotw;
    PyTypeObject *tpw = Py_TYPE(state->w);
    if (!Py_IS_TYPE(state->w, Py_TYPE(state->v)) && tpw->tp_as_number != NULL) {
        slotw = Nb_BinOp(tpw, state->op_slot);
        if (slotw == slotv) {
            slotw = NULL;
        }
    } else {
        slotw = NULL;
    }

    if (slotv){
        if (slotw){
            // Have slotv and slotw
            PyObject *first;
            if (PyType_IsSubtype(tpw, tpv)){
                // do subtype slot? first
                first = state->w;
                state->second = state->v;
                state->switched = true;
            } else {
                first = state->v;
                state->second = state->w;
                state->switched = false;
            }
            result = Call_BinOp(first, state->op_slot, state->v, state->w, inlined);
            RETURNACTION_CHECKINLINED(1)
            if (result == Py_NotImplemented) {
                // need to try second option
                result = Call_BinOp(state->second, state->op_slot, state->v, state->w, inlined);
                assert(CHECKIMMEDIATESLOTRESULT(frame, inlined, state->switched ? state->v : state->w, result, state->op_name));
            }
            return result;
        } else {
            // slotv only
            result = Call_BinOp(state->v, state->op_slot, state->v, state->w, inlined);
            assert(CHECKIMMEDIATESLOTRESULT(frame, inlined, state->v, result, state->op_name));
            return result;
        }
    } else {
        if (slotw) {
            // slotw only
            result = Call_BinOp(state->w, state->op_slot, state->v, state->w, inlined);
            assert(CHECKIMMEDIATESLOTRESULT(frame, inlined, state->w, result, state->op_name));
            return result;
        } else {
            // neither slotv or slotw
            Py_RETURN_NOTIMPLEMENTED;
        }
    }
}

static PyObject *
binary_op1(
    PyObject *v,
    PyObject *w,
    BinarySlotDetails const *op_slot,
    struct _PyInterpreterFrame **inlined
#ifndef NDEBUG
    , const char *op_name
#endif
){
    binary_op1_State state = {
        .base.step = 0,
        .v = v,
        .w = w,
        .op_slot = op_slot,
#ifndef NDEBUG
        .op_name = op_name,
#endif
    };
    return binary_op1_Step(&state, NULL, inlined);
}

#ifdef NDEBUG
#  define BINARY_OP1(v, w, op_slot, inlined, op_name) \
    binary_op1(v, w, op_slot, inlined)
#else
#  define BINARY_OP1(v, w, op_slot, inlined, op_name) \
    binary_op1(v, w, op_slot, inlined, op_name)
#endif

static PyObject *
binop_type_error(PyObject *v, PyObject *w, const char *op_name)
{
    PyErr_Format(PyExc_TypeError,
                 "unsupported operand type(s) for %.100s: "
                 "'%.100s' and '%.100s'",
                 op_name,
                 Py_TYPE(v)->tp_name,
                 Py_TYPE(w)->tp_name);
    return NULL;
}

RETURNACTION_STDCLASSDECLARATION(binary_op)

struct binary_op_State {
    ReturnAction_State base;
    PyObject *v;
    PyObject *w;
    BinarySlotDetails const *op_slot;
    const char *op_name;
};

static void binary_op_WrappedInit(binary_op_State *wrapped, binary_op_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->v = Py_NewRef(state->v);
    wrapped->w = Py_NewRef(state->w);
    wrapped->op_slot = state->op_slot;
    wrapped->op_name = state->op_name;
}

static void binary_op_WrappedDtor(binary_op_State *wrapped){
    Py_DECREF(wrapped->v);
    Py_DECREF(wrapped->w);
}

RETURNACTION_STEPDEFINITION(binary_op, 1)

    result = BINARY_OP1(state->v, state->w, state->op_slot, inlined, state->op_name);
    RETURNACTION_CHECKINLINED(1)
    if (result == Py_NotImplemented) {
        Py_DECREF(result);
        return binop_type_error(state->v, state->w, state->op_name);
    }
    return result;
}

static PyObject *
binary_op(
    PyObject *v,
    PyObject *w,
    BinarySlotDetails const *op_slot,
    const char *op_name,
    struct _PyInterpreterFrame **inlined
)
{
    binary_op_State state = {
        .base.step = 0,
        .v = v,
        .w = w,
        .op_slot = op_slot,
        .op_name = op_name,
    };
    return binary_op_Step(&state, NULL, inlined);
}

/*
  Calling scheme used for ternary operations:

  Order operations are tried until either a valid result or error:
    v.op(v,w,z), w.op(v,w,z), z.op(v,w,z)
 */

RETURNACTION_STDCLASSDECLARATION(ternary_op)

struct ternary_op_State {
    ReturnAction_State base;
    PyObject *v;
    PyObject *w;
    PyObject *z;
    TernarySlotDetails const *op_slot;
    const char *op_name;
    ternaryfunc slotv;
    ternaryfunc slotw;
};

static void ternary_op_WrappedInit(ternary_op_State *wrapped, ternary_op_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->v = Py_NewRef(state->v);
    wrapped->w = Py_NewRef(state->w);
    wrapped->z = Py_NewRef(state->z);
    wrapped->op_slot = state->op_slot;
    wrapped->op_name = state->op_name;
    wrapped->slotw = state->slotv;
    wrapped->slotw = state->slotw;
}

static void ternary_op_WrappedDtor(ternary_op_State *wrapped){
    Py_DECREF(wrapped->v);
    Py_DECREF(wrapped->w);
    Py_DECREF(wrapped->z);
}

RETURNACTION_STEPDEFINITION(ternary_op, 4)

    PyNumberMethods *mv = Py_TYPE(state->v)->tp_as_number;
    state->slotv = mv ? Nb_TernOp(Py_TYPE(state->v), state->op_slot) : NULL;
    PyNumberMethods *mw = Py_TYPE(state->w)->tp_as_number;

    if (!Py_IS_TYPE(state->w, Py_TYPE(state->v)) && mw != NULL) {
        state->slotw = Nb_TernOp(Py_TYPE(state->w), state->op_slot);
        if (state->slotw == state->slotv) {
            state->slotw = NULL;
        }
    } else {
        state->slotw = NULL;
    }

    if (state->slotv) {
        if (state->slotw && PyType_IsSubtype(Py_TYPE(state->w), Py_TYPE(state->v))) {
            result = Call_TernOp(state->w, state->op_slot, state->v, state->w, state->z, inlined);
            RETURNACTION_CHECKINLINED(1)
            if (result != Py_NotImplemented) {
                assert(_Py_CheckSlotResult(state->v, state->op_name, result != NULL));
                return result;
            }
            Py_DECREF(result); /* can't do it */
            state->slotw = NULL;
        }
        result = Call_TernOp(state->v, state->op_slot, state->v, state->w, state->z, inlined);
        RETURNACTION_CHECKINLINED(2)
        assert(_Py_CheckSlotResult(state->v, state->op_name, result != NULL));
        if (result != Py_NotImplemented) {
            return result;
        }
        Py_DECREF(result); /* can't do it */
    }
    if (state->slotw) {
        result = Call_TernOp(state->w, state->op_slot, state->v, state->w, state->z, inlined);
        RETURNACTION_CHECKINLINED(3)
        assert(_Py_CheckSlotResult(state->w, state->op_name, result != NULL));
        if (result != Py_NotImplemented) {
            return result;
        }
        Py_DECREF(result); /* can't do it */
    }

    PyNumberMethods *mz = Py_TYPE(state->z)->tp_as_number;
    if (mz != NULL) {
        ternaryfunc slotz = Nb_TernOp(Py_TYPE(state->z), state->op_slot);
        if (slotz == state->slotv || slotz == state->slotw) {
            slotz = NULL;
        }
        if (slotz) {
            result = Call_TernOp(state->z, state->op_slot, state->v, state->w, state->z, inlined);
            RETURNACTION_CHECKINLINED(4)
            assert(_Py_CheckSlotResult(state->z, state->op_name, result != NULL));
            if (result != Py_NotImplemented) {
                return result;
            }
            Py_DECREF(result); /* can't do it */
        }
    }

    if (state->z == Py_None) {
        PyErr_Format(
            PyExc_TypeError,
            "unsupported operand type(s) for %.100s: "
            "'%.100s' and '%.100s'",
            state->op_name,
            Py_TYPE(state->v)->tp_name,
            Py_TYPE(state->w)->tp_name);
    }
    else {
        PyErr_Format(
            PyExc_TypeError,
            "unsupported operand type(s) for %.100s: "
            "'%.100s', '%.100s', '%.100s'",
            state->op_name,
            Py_TYPE(state->v)->tp_name,
            Py_TYPE(state->w)->tp_name,
            Py_TYPE(state->z)->tp_name);
    }
    return NULL;
}

static PyObject *
ternary_op(
    PyObject *v,
    PyObject *w,
    PyObject *z,
    TernarySlotDetails const *op_slot,
    struct _PyInterpreterFrame **inlined,
    const char *op_name
)
{
    ternary_op_State state = {
        .base.step = 0,
        .v = v,
        .w = w,
        .z = z,
        .op_slot = op_slot,
        .op_name = op_name,
    };
    return ternary_op_Step(&state, NULL, inlined);
}

#define BINARY_FUNC(func, op, op_name) \
    PyObject * \
    _##func##_Inlineable(PyObject *v, PyObject *w, struct _PyInterpreterFrame **inlined) { \
        return binary_op(v, w, &SlotDetails_##op, op_name, inlined); \
    } \
    PyObject * \
    func(PyObject *v, PyObject *w) { \
        return _##func##_Inlineable(v, w, NULL); \
    }

BINARY_FUNC(PyNumber_Or, nb_or, "|")
BINARY_FUNC(PyNumber_Xor, nb_xor, "^")
BINARY_FUNC(PyNumber_And, nb_and, "&")
BINARY_FUNC(PyNumber_Lshift, nb_lshift, "<<")
BINARY_FUNC(PyNumber_Rshift, nb_rshift, ">>")
BINARY_FUNC(PyNumber_Subtract, nb_subtract, "-")
BINARY_FUNC(PyNumber_Divmod, nb_divmod, "divmod()")


RETURNACTION_STDCLASSDECLARATION(_PyNumber_Add_Inlineable)

struct _PyNumber_Add_Inlineable_State {
    ReturnAction_State base;
    PyObject *v;
    PyObject *w;
};

static void _PyNumber_Add_Inlineable_WrappedInit(_PyNumber_Add_Inlineable_State *wrapped, _PyNumber_Add_Inlineable_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->v = Py_NewRef(state->v);
    wrapped->w = Py_NewRef(state->w);
}

static void _PyNumber_Add_Inlineable_WrappedDtor(_PyNumber_Add_Inlineable_State *wrapped){
    Py_DECREF(wrapped->v);
    Py_DECREF(wrapped->w);
}

RETURNACTION_STEPDEFINITION(_PyNumber_Add_Inlineable, 1)

    result = BINARY_OP1(state->v, state->w, &SlotDetails_nb_add, inlined, "+");
    RETURNACTION_CHECKINLINED(1)
    assert(_Py_CheckSlotResult(state->v, "+", result != NULL));
    if (result != Py_NotImplemented) {
        return result;
    }
    Py_DECREF(result);

    PySequenceMethods *m = Py_TYPE(state->v)->tp_as_sequence;
    if (m && m->sq_concat) {
        result = PyType_Call_sq_concat(Py_TYPE(state->v), state->v, state->w);
        assert(_Py_CheckSlotResult(state->v, "+", result != NULL));
        return result;
    }

    return binop_type_error(state->v, state->w, "+");
}

PyObject *
_PyNumber_Add_Inlineable(PyObject *v, PyObject *w, struct _PyInterpreterFrame **inlined)
{
    _PyNumber_Add_Inlineable_State state = {
        .base.step = 0,
        .v = v,
        .w = w,
    };
    return _PyNumber_Add_Inlineable_Step(&state, NULL, inlined);
}

PyObject *
PyNumber_Add(PyObject *v, PyObject *w)
{
    return _PyNumber_Add_Inlineable(v, w, NULL);
}

static PyObject *
sequence_repeat(
    PyObject * (*repeatfunc)(PyTypeObject *tp, PyObject *, Py_ssize_t),
    PyObject *seq,
    PyObject *n
) {
    Py_ssize_t count;
    if (_PyIndex_Check(n)) {
        count = PyNumber_AsSsize_t(n, PyExc_OverflowError);
        if (count == -1 && PyErr_Occurred()) {
            return NULL;
        }
    }
    else {
        return type_error("can't multiply sequence by "
                          "non-int of type '%.200s'", n);
    }
    PyObject *res = (*repeatfunc)(Py_TYPE(seq), seq, count);
    assert(_Py_CheckSlotResult(seq, "*", res != NULL));
    return res;
}


RETURNACTION_STDCLASSDECLARATION(_PyNumber_Multiply_Inlineable)

struct _PyNumber_Multiply_Inlineable_State {
    ReturnAction_State base;
    PyObject *v;
    PyObject *w;
};

static void _PyNumber_Multiply_Inlineable_WrappedInit(_PyNumber_Multiply_Inlineable_State *wrapped, _PyNumber_Multiply_Inlineable_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->v = Py_NewRef(state->v);
    wrapped->w = Py_NewRef(state->w);
}

static void _PyNumber_Multiply_Inlineable_WrappedDtor(_PyNumber_Multiply_Inlineable_State *wrapped){
    Py_DECREF(wrapped->v);
    Py_DECREF(wrapped->w);
}

RETURNACTION_STEPDEFINITION(_PyNumber_Multiply_Inlineable, 1)

    result = BINARY_OP1(state->v, state->w, &SlotDetails_nb_multiply, inlined, "*");
    RETURNACTION_CHECKINLINED(1)
    if (result == Py_NotImplemented) {
        PySequenceMethods *mv = Py_TYPE(state->v)->tp_as_sequence;
        PySequenceMethods *mw = Py_TYPE(state->w)->tp_as_sequence;
        Py_DECREF(result);
        if  (mv && mv->sq_repeat) {
            return sequence_repeat(PyType_Call_sq_repeat, state->v, state->w);
        }
        else if (mw && mw->sq_repeat) {
            return sequence_repeat(PyType_Call_sq_repeat, state->w, state->v);
        }
        result = binop_type_error(state->v, state->w, "*");
    }
    return result;
}

PyObject *
_PyNumber_Multiply_Inlineable(PyObject *v, PyObject *w, struct _PyInterpreterFrame **inlined)
{
    _PyNumber_Multiply_Inlineable_State state = {
        .base.step = 0,
        .v = v,
        .w = w,
    };
    return _PyNumber_Multiply_Inlineable_Step(&state, NULL, inlined);
}

PyObject *
PyNumber_Multiply(PyObject *v, PyObject *w)
{
    return _PyNumber_Multiply_Inlineable(v, w, NULL);
}

BINARY_FUNC(PyNumber_MatrixMultiply, nb_matrix_multiply, "@")
BINARY_FUNC(PyNumber_FloorDivide, nb_floor_divide, "//")
BINARY_FUNC(PyNumber_TrueDivide, nb_true_divide, "/")
BINARY_FUNC(PyNumber_Remainder, nb_remainder, "%")

PyObject *
_PyNumber_Power_Inlineable(PyObject *v, PyObject *w, PyObject *z, struct _PyInterpreterFrame **inlined)
{
    return ternary_op(v, w, z, &SlotDetails_nb_power, inlined, "** or pow()");
}

PyObject *
PyNumber_Power(PyObject *v, PyObject *w, PyObject *z)
{
    return _PyNumber_Power_Inlineable(v, w, z, NULL);
}

PyObject *
_PyNumber_PowerNoMod_Inlineable(PyObject *lhs, PyObject *rhs, struct _PyInterpreterFrame **inlined)
{
    return _PyNumber_Power_Inlineable(lhs, rhs, Py_None, inlined);
}

/* Binary in-place operators */

/* The in-place operators are defined to fall back to the 'normal',
   non in-place operations, if the in-place methods are not in place.

   - If the left hand object has the appropriate struct members, and
     they are filled, call the appropriate function and return the
     result.  No coercion is done on the arguments; the left-hand object
     is the one the operation is performed on, and it's up to the
     function to deal with the right-hand object.

   - Otherwise, in-place modification is not supported. Handle it exactly as
     a non in-place operation of the same kind.

   */

RETURNACTION_STDCLASSDECLARATION(binary_iop1)

struct binary_iop1_State {
    ReturnAction_State base;
    PyObject *v;
    PyObject *w;
    BinarySlotDetails const *iop_slot;
    BinarySlotDetails const *op_slot;
#ifndef NDEBUG
    const char *op_name;
#endif
};

static void binary_iop1_WrappedInit(binary_iop1_State *wrapped, binary_iop1_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->v = Py_NewRef(state->v);
    wrapped->w = Py_NewRef(state->w);
    wrapped->iop_slot = state->iop_slot;
    wrapped->op_slot = state->op_slot;
#ifndef NDEBUG
    wrapped->op_name = state->op_name;
#endif
}

static void binary_iop1_WrappedDtor(binary_iop1_State *wrapped){
    Py_DECREF(wrapped->v);
    Py_DECREF(wrapped->w);
}

RETURNACTION_STEPDEFINITION(binary_iop1, 1)

    PyNumberMethods *mv = Py_TYPE(state->v)->tp_as_number;
    if (mv != NULL) {
        binaryfunc slot = Nb_BinOp(Py_TYPE(state->v), state->iop_slot);
        if (slot) {
            // TBD: hanlding inlined function properly
            result = Call_BinOp(state->v, state->iop_slot, state->v, state->w, inlined);
            RETURNACTION_CHECKINLINED(1)
            assert(_Py_CheckSlotResult(state->v, state->op_name, result != NULL));
            if (result != Py_NotImplemented) {
                return result;
            }
            Py_DECREF(result);
        }
    }
#ifdef NDEBUG
    return binary_op1(state->v, state->w, state->op_slot, inlined);
#else
    return binary_op1(state->v, state->w, state->op_slot, inlined, state->op_name);
#endif
}

static PyObject *
binary_iop1(
    PyObject *v,
    PyObject *w,
    BinarySlotDetails const *iop_slot,
    BinarySlotDetails const *op_slot,
    struct _PyInterpreterFrame **inlined
#ifndef NDEBUG
    , const char *op_name
#endif
            )
{
    binary_iop1_State state = {
        .base.step = 0,
        .v = v,
        .w = w,
        .iop_slot = iop_slot,
        .op_slot = op_slot,
#ifndef NDEBUG
        .op_name = op_name,
#endif
    };
    return binary_iop1_Step(&state, NULL, inlined);
}

#ifdef NDEBUG
#  define BINARY_IOP1(v, w, iop_slot, op_slot, inlined, op_name) \
    binary_iop1(v, w, iop_slot, op_slot, inlined)
#else
#  define BINARY_IOP1(v, w, iop_slot, op_slot, inlined, op_name) \
    binary_iop1(v, w, iop_slot, op_slot, inlined, op_name)
#endif

RETURNACTION_STDCLASSDECLARATION(binary_iop)

struct binary_iop_State {
    ReturnAction_State base;
    PyObject *v;
    PyObject *w;
    BinarySlotDetails const *iop_slot;
    BinarySlotDetails const *op_slot;
    const char *op_name;
};

static void binary_iop_WrappedInit(binary_iop_State *wrapped, binary_iop_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->v = Py_NewRef(state->v);
    wrapped->w = Py_NewRef(state->w);
    wrapped->iop_slot = state->iop_slot;
    wrapped->op_slot = state->op_slot;
    wrapped->op_name = state->op_name;
}

static void binary_iop_WrappedDtor(binary_iop_State *wrapped){
    Py_DECREF(wrapped->v);
    Py_DECREF(wrapped->w);
}

RETURNACTION_STEPDEFINITION(binary_iop, 1)

    result = BINARY_IOP1(state->v, state->w, state->iop_slot, state->op_slot, inlined, state->op_name);
    RETURNACTION_CHECKINLINED(1)
    if (result == Py_NotImplemented) {
        Py_DECREF(result);
        return binop_type_error(state->v, state->w, state->op_name);
    }
    return result;
}

static PyObject *
binary_iop(
    PyObject *v,
    PyObject *w,
    BinarySlotDetails const *iop_slot,
    BinarySlotDetails const *op_slot,
    struct _PyInterpreterFrame **inlined,
    const char *op_name)
{
    binary_iop_State state = {
        .base.step = 0,
        .v = v,
        .w = w,
        .iop_slot = iop_slot,
        .op_slot = op_slot,
        .op_name = op_name,
    };
    return binary_iop_Step(&state, NULL, inlined);
}


RETURNACTION_STDCLASSDECLARATION(ternary_iop)

struct ternary_iop_State {
    ReturnAction_State base;
    PyObject *v;
    PyObject *w;
    PyObject *z;
    TernarySlotDetails const *iop_slot;
    TernarySlotDetails const *op_slot;
    const char *op_name;
};

static void ternary_iop_WrappedInit(ternary_iop_State *wrapped, ternary_iop_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->v = Py_NewRef(state->v);
    wrapped->w = Py_NewRef(state->w);
    wrapped->z = Py_NewRef(state->z);
    wrapped->iop_slot = state->iop_slot;
    wrapped->op_slot = state->op_slot;
    wrapped->op_name = state->op_name;
}

static void ternary_iop_WrappedDtor(ternary_iop_State *wrapped){
    Py_DECREF(wrapped->v);
    Py_DECREF(wrapped->w);
    Py_DECREF(wrapped->z);
}

RETURNACTION_STEPDEFINITION(ternary_iop, 1)

    PyTypeObject *tp = Py_TYPE(state->v);
    PyNumberMethods *mv = tp->tp_as_number;
    if (mv != NULL) {
        ternaryfunc slot = Nb_TernOp(tp, state->iop_slot);
        if (slot) {
            result = state->iop_slot->call_inlineable(tp, state->v, state->w, state->z, inlined);
            RETURNACTION_CHECKINLINED(1)
            assert(_Py_CheckSlotResult(state->v, state->op_name, result != NULL));
            if (result != Py_NotImplemented) {
                return result;
            }
            Py_DECREF(result);
        }
    }
    return ternary_op(state->v, state->w, state->z, state->op_slot, inlined, state->op_name);
}

static PyObject *
ternary_iop(
    PyObject *v,
    PyObject *w,
    PyObject *z,
    struct _PyInterpreterFrame **inlined,
    TernarySlotDetails const *iop_slot,
    TernarySlotDetails const *op_slot,
    const char *op_name
)
{
    ternary_iop_State state = {
        .base.step = 0,
        .v = v,
        .w = w,
        .z = z,
        .iop_slot = iop_slot,
        .op_slot = op_slot,
        .op_name = op_name,
    };
    return ternary_iop_Step(&state, NULL, inlined);
}

#define INPLACE_BINOP(func, iop, op, op_name) \
    PyObject * \
    _##func##_Inlineable(PyObject *v, PyObject *w, struct _PyInterpreterFrame **inlined) { \
        return binary_iop(v, w, &SlotDetails_##iop, &SlotDetails_##op, inlined, op_name); \
    } \
    PyObject * \
    func(PyObject *v, PyObject *w) { \
        return _##func##_Inlineable(v, w, NULL); \
    }

INPLACE_BINOP(PyNumber_InPlaceOr, nb_inplace_or, nb_or, "|=")
INPLACE_BINOP(PyNumber_InPlaceXor, nb_inplace_xor, nb_xor, "^=")
INPLACE_BINOP(PyNumber_InPlaceAnd, nb_inplace_and, nb_and, "&=")
INPLACE_BINOP(PyNumber_InPlaceLshift, nb_inplace_lshift, nb_lshift, "<<=")
INPLACE_BINOP(PyNumber_InPlaceRshift, nb_inplace_rshift, nb_rshift, ">>=")
INPLACE_BINOP(PyNumber_InPlaceSubtract, nb_inplace_subtract, nb_subtract, "-=")
INPLACE_BINOP(PyNumber_InPlaceMatrixMultiply, nb_inplace_matrix_multiply, nb_matrix_multiply, "@=")
INPLACE_BINOP(PyNumber_InPlaceFloorDivide, nb_inplace_floor_divide, nb_floor_divide, "//=")
INPLACE_BINOP(PyNumber_InPlaceTrueDivide, nb_inplace_true_divide, nb_true_divide,  "/=")
INPLACE_BINOP(PyNumber_InPlaceRemainder, nb_inplace_remainder, nb_remainder, "%=")

RETURNACTION_STDCLASSDECLARATION(_PyNumber_InPlaceAdd_Inlineable)

struct _PyNumber_InPlaceAdd_Inlineable_State {
    ReturnAction_State base;
    PyObject *v;
    PyObject *w;
};

static void _PyNumber_InPlaceAdd_Inlineable_WrappedInit(_PyNumber_InPlaceAdd_Inlineable_State *wrapped, _PyNumber_InPlaceAdd_Inlineable_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->v = Py_NewRef(state->v);
    wrapped->w = Py_NewRef(state->w);
}

static void _PyNumber_InPlaceAdd_Inlineable_WrappedDtor(_PyNumber_InPlaceAdd_Inlineable_State *wrapped){
    Py_DECREF(wrapped->v);
    Py_DECREF(wrapped->w);
}

RETURNACTION_STEPDEFINITION(_PyNumber_InPlaceAdd_Inlineable, 1)

    result = BINARY_IOP1(
        state->v, state->w,
        &SlotDetails_nb_inplace_add,
        &SlotDetails_nb_add,
        inlined,
        "+=");
    RETURNACTION_CHECKINLINED(1)
    if (result == Py_NotImplemented) {
        PySequenceMethods *m = Py_TYPE(state->v)->tp_as_sequence;
        Py_DECREF(result);
        if (m != NULL) {
            if (m->sq_inplace_concat){
                result = PyType_Call_sq_inplace_concat(Py_TYPE(state->v), state->v, state->w);
                assert(_Py_CheckSlotResult(state->v, "+=", result != NULL));
                return result;
            } else if (m->sq_concat){
                result = PyType_Call_sq_concat(Py_TYPE(state->v), state->v, state->w);
                assert(_Py_CheckSlotResult(state->v, "+=", result != NULL));
                return result;
            }
        }
        result = binop_type_error(state->v, state->w, "+=");
    }
    return result;
}

PyObject *
_PyNumber_InPlaceAdd_Inlineable(PyObject *v, PyObject *w, struct _PyInterpreterFrame **inlined)
{
    _PyNumber_InPlaceAdd_Inlineable_State state = {
        .base.step = 0,
        .v = v,
        .w = w,
    };
    return _PyNumber_InPlaceAdd_Inlineable_Step(&state, NULL, inlined);
}

PyObject *
PyNumber_InPlaceAdd(PyObject *v, PyObject *w)
{
    return _PyNumber_InPlaceAdd_Inlineable(v, w, NULL);
}

RETURNACTION_STDCLASSDECLARATION(_PyNumber_InPlaceMultiply_Inlineable)

struct _PyNumber_InPlaceMultiply_Inlineable_State {
    ReturnAction_State base;
    PyObject *v;
    PyObject *w;
};

static void _PyNumber_InPlaceMultiply_Inlineable_WrappedInit(_PyNumber_InPlaceMultiply_Inlineable_State *wrapped, _PyNumber_InPlaceMultiply_Inlineable_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->v = Py_NewRef(state->v);
    wrapped->w = Py_NewRef(state->w);
}

static void _PyNumber_InPlaceMultiply_Inlineable_WrappedDtor(_PyNumber_InPlaceMultiply_Inlineable_State *wrapped){
    Py_DECREF(wrapped->v);
    Py_DECREF(wrapped->w);
}

RETURNACTION_STEPDEFINITION(_PyNumber_InPlaceMultiply_Inlineable, 1)

    result = BINARY_IOP1(
        state->v, state->w,
        &SlotDetails_nb_inplace_multiply,
        &SlotDetails_nb_multiply,
        inlined,
        "*=");
    RETURNACTION_CHECKINLINED(1)
    if (result == Py_NotImplemented) {
        PySequenceMethods *mv = Py_TYPE(state->v)->tp_as_sequence;
        PySequenceMethods *mw = Py_TYPE(state->w)->tp_as_sequence;
        Py_DECREF(result);
        if (mv != NULL) {
            if (mv->sq_inplace_repeat)
                return sequence_repeat(PyType_Call_sq_inplace_repeat, state->v, state->w);
            if (mv->sq_repeat)
                return sequence_repeat(PyType_Call_sq_repeat, state->v, state->w);
        }
        else if (mw != NULL) {
            /* Note that the right hand operand should not be
             * mutated in this case so sq_inplace_repeat is not
             * used. */
            if (mw->sq_repeat)
                return sequence_repeat(PyType_Call_sq_repeat, state->w, state->v);
        }
        result = binop_type_error(state->v, state->w, "*=");
    }
    return result;
}

PyObject *
_PyNumber_InPlaceMultiply_Inlineable(PyObject *v, PyObject *w, struct _PyInterpreterFrame **inlined)
{
    _PyNumber_InPlaceMultiply_Inlineable_State state = {
        .base.step = 0,
        .v = v,
        .w = w,
    };
    return _PyNumber_InPlaceMultiply_Inlineable_Step(&state, NULL, inlined);
}

PyObject *
PyNumber_InPlaceMultiply(PyObject *v, PyObject *w)
{
    return _PyNumber_InPlaceMultiply_Inlineable(v, w, NULL);
}

PyObject *
_PyNumber_InPlacePower_Inlineable(PyObject *v, PyObject *w, PyObject *z, struct _PyInterpreterFrame **inlined)
{
    return ternary_iop(
        v, w, z,
        inlined,
        &SlotDetails_nb_inplace_power,
        &SlotDetails_nb_power,
        "**="
    );
}

PyObject *
PyNumber_InPlacePower(PyObject *v, PyObject *w, PyObject *z)
{
    return _PyNumber_InPlacePower_Inlineable(v, w, z, NULL);
}

PyObject *
_PyNumber_InPlacePowerNoMod_Inlineable(PyObject *lhs, PyObject *rhs, struct _PyInterpreterFrame **inlined)
{
    return _PyNumber_InPlacePower_Inlineable(lhs, rhs, Py_None, inlined);
}


/* Unary operators and functions */

#define UNARY_FUNC(func, op, meth_name, descr) \
    PyObject * \
    func##_Inlineable(PyObject *o, struct _PyInterpreterFrame **inlined) { \
        if (o == NULL) { \
            return null_error(); \
        } \
 \
        PyTypeObject *tp = Py_TYPE(o); \
        PyNumberMethods *m = tp->tp_as_number; \
        if (m && m->op) { \
            struct _PyInterpreterFrame *frame = inlined ? *inlined : NULL; \
            PyObject *res = PyType_Call_##op##_Inlineable(tp, o, inlined); \
            if (!inlined || frame == *inlined) { \
                assert(_Py_CheckSlotResult(o, #meth_name, res != NULL)); \
            } \
            return res; \
        } \
 \
        return type_error("bad operand type for "descr": '%.200s'", o); \
    } \
 \
    PyObject * \
    func(PyObject *o) { \
        return func##_Inlineable(o, NULL); \
    }

UNARY_FUNC(PyNumber_Negative, nb_negative, __neg__, "unary -")
UNARY_FUNC(PyNumber_Positive, nb_positive, __pos__, "unary +")
UNARY_FUNC(PyNumber_Invert, nb_invert, __invert__, "unary ~")
UNARY_FUNC(PyNumber_Absolute, nb_absolute, __abs__, "abs()")


int
PyIndex_Check(PyObject *obj)
{
    return _PyIndex_Check(obj);
}


/* Return a Python int from the object item.
   Can return an instance of int subclass.
   Raise TypeError if the result is not an int
   or if the object cannot be interpreted as an index.
*/
RETURNACTION_STDCLASSDECLARATION(_PyNumber_Index_Inlineable)

struct _PyNumber_Index_Inlineable_State {
    ReturnAction_State base;
    PyObject *item;
};

static void _PyNumber_Index_Inlineable_WrappedInit(_PyNumber_Index_Inlineable_State *wrapped, _PyNumber_Index_Inlineable_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->item = Py_NewRef(state->item);
}

static void _PyNumber_Index_Inlineable_WrappedDtor(_PyNumber_Index_Inlineable_State *wrapped){
    Py_DECREF(wrapped->item);
}

RETURNACTION_STEPDEFINITION(_PyNumber_Index_Inlineable, 1)

    if (state->item == NULL) {
        return null_error();
    }

    if (PyLong_Check(state->item)) {
        return Py_NewRef(state->item);
    }
    if (!_PyIndex_Check(state->item)) {
        PyErr_Format(PyExc_TypeError,
                     "'%.200s' object cannot be interpreted "
                     "as an integer", Py_TYPE(state->item)->tp_name);
        return NULL;
    }

    result = PyType_Call_nb_index_Inlineable(Py_TYPE(state->item), state->item, inlined);
    RETURNACTION_CHECKINLINED(1)
    assert(_Py_CheckSlotResult(state->item, "__index__", result != NULL));
    if (!result || PyLong_CheckExact(result)) {
        return result;
    }

    if (!PyLong_Check(result)) {
        PyErr_Format(PyExc_TypeError,
                     "__index__ returned non-int (type %.200s)",
                     Py_TYPE(result)->tp_name);
        Py_DECREF(result);
        return NULL;
    }
    /* Issue #17576: warn if 'result' not of exact type int. */
    if (PyErr_WarnFormat(PyExc_DeprecationWarning, 1,
            "__index__ returned non-int (type %.200s).  "
            "The ability to return an instance of a strict subclass of int "
            "is deprecated, and may be removed in a future version of Python.",
            Py_TYPE(result)->tp_name)) {
        Py_DECREF(result);
        return NULL;
    }
    return result;
}

PyObject *
_PyNumber_Index_Inlineable(PyObject *item, struct _PyInterpreterFrame **inlined)
{
    _PyNumber_Index_Inlineable_State state = {
        .base.step = 0,
        .item = item,
    };
    return _PyNumber_Index_Inlineable_Step(&state, NULL, inlined);
}

PyObject *
_PyNumber_Index(PyObject *item)
{
    return _PyNumber_Index_Inlineable(item, NULL);
}

/* Return an exact Python int from the object item.
   Raise TypeError if the result is not an int
   or if the object cannot be interpreted as an index.
*/
RETURNACTION_STDCLASSDECLARATION(PyNumber_Index_Inlineable)

struct PyNumber_Index_Inlineable_State {
    ReturnAction_State base;
    PyObject *item;
};

static void PyNumber_Index_Inlineable_WrappedInit(PyNumber_Index_Inlineable_State *wrapped, PyNumber_Index_Inlineable_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
}

static void PyNumber_Index_Inlineable_WrappedDtor(PyNumber_Index_Inlineable_State *wrapped){
}

RETURNACTION_STEPDEFINITION(PyNumber_Index_Inlineable, 1)

    result = _PyNumber_Index_Inlineable(state->item, inlined);
    RETURNACTION_CHECKINLINED(1)
    if (result != NULL && !PyLong_CheckExact(result)) {
        Py_SETREF(result, _PyLong_Copy((PyLongObject *)result));
    }
    return result;
}

PyObject *
PyNumber_Index_Inlineable(PyObject *item, struct _PyInterpreterFrame **inlined)
{
    PyNumber_Index_Inlineable_State state = {
        .base.step = 0,
        .item = item,
    };
    return PyNumber_Index_Inlineable_Step(&state, NULL, inlined);
}

PyObject *
PyNumber_Index(PyObject *item)
{
    return PyNumber_Index_Inlineable(item, NULL);
}

/* Return an error on Overflow only if err is not NULL*/

Py_ssize_t
PyNumber_AsSsize_t(PyObject *item, PyObject *err)
{
    Py_ssize_t result;
    PyObject *runerr;
    PyObject *value = _PyNumber_Index(item);
    if (value == NULL)
        return -1;

    /* We're done if PyLong_AsSsize_t() returns without error. */
    result = PyLong_AsSsize_t(value);
    if (result != -1)
        goto finish;

    PyThreadState *tstate = _PyThreadState_GET();
    runerr = _PyErr_Occurred(tstate);
    if (!runerr) {
        goto finish;
    }

    /* Error handling code -- only manage OverflowError differently */
    if (!PyErr_GivenExceptionMatches(runerr, PyExc_OverflowError)) {
        goto finish;
    }
    _PyErr_Clear(tstate);

    /* If no error-handling desired then the default clipping
       is sufficient. */
    if (!err) {
        assert(PyLong_Check(value));
        /* Whether or not it is less than or equal to
           zero is determined by the sign of ob_size
        */
        if (_PyLong_IsNegative((PyLongObject *)value))
            result = PY_SSIZE_T_MIN;
        else
            result = PY_SSIZE_T_MAX;
    }
    else {
        /* Otherwise replace the error with caller's error object. */
        _PyErr_Format(tstate, err,
                      "cannot fit '%.200s' into an index-sized integer",
                      Py_TYPE(item)->tp_name);
    }

 finish:
    Py_DECREF(value);
    return result;
}



RETURNACTION_STDCLASSDECLARATION(PyNumber_Long_Inlineable)

struct PyNumber_Long_Inlineable_State {
    ReturnAction_State base;
    PyObject *o;
};

static void PyNumber_Long_Inlineable_WrappedInit(PyNumber_Long_Inlineable_State *wrapped, PyNumber_Long_Inlineable_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->o = Py_NewRef(state->o);
}

static void PyNumber_Long_Inlineable_WrappedDtor(PyNumber_Long_Inlineable_State *wrapped){
    Py_DECREF(wrapped->o);
}

RETURNACTION_STEPDEFINITION(PyNumber_Long_Inlineable, 1)

    PyNumberMethods *m;
    Py_buffer view;

    if (state->o == NULL) {
        return null_error();
    }

    if (PyLong_CheckExact(state->o)) {
        return Py_NewRef(state->o);
    }
    m = Py_TYPE(state->o)->tp_as_number;
    if (m && m->nb_int) { /* This should include subclasses of int */
        /* Convert using the nb_int slot, which should return something
           of exact type int. */
        result = PyType_Call_nb_int_Inlineable(Py_TYPE(state->o), state->o, inlined);
        RETURNACTION_CHECKINLINED(1)
        assert(_Py_CheckSlotResult(state->o, "__int__", result != NULL));
        if (!result || PyLong_CheckExact(result)) {
            return result;
        }

        if (!PyLong_Check(result)) {
            PyErr_Format(PyExc_TypeError,
                         "__int__ returned non-int (type %.200s)",
                         Py_TYPE(result)->tp_name);
            Py_DECREF(result);
            return NULL;
        }
        /* Issue #17576: warn if 'result' not of exact type int. */
        if (PyErr_WarnFormat(PyExc_DeprecationWarning, 1,
                "__int__ returned non-int (type %.200s).  "
                "The ability to return an instance of a strict subclass of int "
                "is deprecated, and may be removed in a future version of Python.",
                Py_TYPE(result)->tp_name)) {
            Py_DECREF(result);
            return NULL;
        }
        Py_SETREF(result, _PyLong_Copy((PyLongObject *)result));
        return result;
    }
    if (m && m->nb_index) {
        return PyNumber_Index_Inlineable(state->o, inlined);
    }

    if (PyUnicode_Check(state->o))
        /* The below check is done in PyLong_FromUnicodeObject(). */
        return PyLong_FromUnicodeObject(state->o, 10);

    if (PyBytes_Check(state->o))
        /* need to do extra error checking that PyLong_FromString()
         * doesn't do.  In particular int('9\x005') must raise an
         * exception, not truncate at the null.
         */
        return _PyLong_FromBytes(PyBytes_AS_STRING(state->o),
                                 PyBytes_GET_SIZE(state->o), 10);

    if (PyByteArray_Check(state->o))
        return _PyLong_FromBytes(PyByteArray_AS_STRING(state->o),
                                 PyByteArray_GET_SIZE(state->o), 10);

    if (PyObject_GetBuffer(state->o, &view, PyBUF_SIMPLE) == 0) {
        PyObject *bytes;

        /* Copy to NUL-terminated buffer. */
        bytes = PyBytes_FromStringAndSize((const char *)view.buf, view.len);
        if (bytes == NULL) {
            PyBuffer_Release(&view);
            return NULL;
        }
        result = _PyLong_FromBytes(PyBytes_AS_STRING(bytes),
                                   PyBytes_GET_SIZE(bytes), 10);
        Py_DECREF(bytes);
        PyBuffer_Release(&view);
        return result;
    }

    return type_error("int() argument must be a string, a bytes-like object "
                      "or a real number, not '%.200s'", state->o);
}

PyObject *
PyNumber_Long_Inlineable(PyObject *o, struct _PyInterpreterFrame **inlined)
{
    PyNumber_Long_Inlineable_State state = {
        .base.step = 0,
        .o = o,
    };
    return PyNumber_Long_Inlineable_Step(&state, NULL, inlined);
}

PyObject *
PyNumber_Long(PyObject *o)
{
    return PyNumber_Long_Inlineable(o, NULL);
}


RETURNACTION_STDCLASSDECLARATION(PyNumber_Float_Inlineable)

struct PyNumber_Float_Inlineable_State {
    ReturnAction_State base;
    PyObject *o;
};

static void PyNumber_Float_Inlineable_WrappedInit(PyNumber_Float_Inlineable_State *wrapped, PyNumber_Float_Inlineable_State *state){
    ReturnAction_BaseWrappedInit(&wrapped->base, &state->base);
    wrapped->o = Py_NewRef(state->o);
}

static void PyNumber_Float_Inlineable_WrappedDtor(PyNumber_Float_Inlineable_State *wrapped){
    Py_DECREF(wrapped->o);
}

RETURNACTION_STEPDEFINITION(PyNumber_Float_Inlineable, 2)
    if (state->o == NULL) {
        return null_error();
    }

    if (PyFloat_CheckExact(state->o)) {
        return Py_NewRef(state->o);
    }

    PyNumberMethods *m = Py_TYPE(state->o)->tp_as_number;
    if (m && m->nb_float) { /* This should include subclasses of float */
        result = PyType_Call_nb_float_Inlineable(Py_TYPE(state->o), state->o, inlined);
        RETURNACTION_CHECKINLINED(1)
        assert(_Py_CheckSlotResult(state->o, "__float__", result != NULL));
        if (!result || PyFloat_CheckExact(result)) {
            return result;
        }

        if (!PyFloat_Check(result)) {
            PyErr_Format(PyExc_TypeError,
                         "%.50s.__float__ returned non-float (type %.50s)",
                         Py_TYPE(state->o)->tp_name, Py_TYPE(result)->tp_name);
            Py_DECREF(result);
            return NULL;
        }
        /* Issue #26983: warn if 'res' not of exact type float. */
        if (PyErr_WarnFormat(PyExc_DeprecationWarning, 1,
                "%.50s.__float__ returned non-float (type %.50s).  "
                "The ability to return an instance of a strict subclass of float "
                "is deprecated, and may be removed in a future version of Python.",
                Py_TYPE(state->o)->tp_name, Py_TYPE(result)->tp_name)) {
            Py_DECREF(result);
            return NULL;
        }
        double val = PyFloat_AS_DOUBLE(result);
        Py_DECREF(result);
        return PyFloat_FromDouble(val);
    }

    if (m && m->nb_index) {
        result = _PyNumber_Index_Inlineable(state->o, inlined);
        RETURNACTION_CHECKINLINED(2)
        if (!result) {
            return NULL;
        }
        double val = PyLong_AsDouble(result);
        Py_DECREF(result);
        if (val == -1.0 && PyErr_Occurred()) {
            return NULL;
        }
        return PyFloat_FromDouble(val);
    }

    /* A float subclass with nb_float == NULL */
    if (PyFloat_Check(state->o)) {
        return PyFloat_FromDouble(PyFloat_AS_DOUBLE(state->o));
    }
    return PyFloat_FromString(state->o);
}

PyObject *
PyNumber_Float_Inlineable(PyObject *o, struct _PyInterpreterFrame **inlined)
{
    PyNumber_Float_Inlineable_State state = {
        .base.step = 0,
        .o = o,
    };
    return PyNumber_Float_Inlineable_Step(&state, NULL, inlined);
}

PyObject *
PyNumber_Float(PyObject *o)
{
    return PyNumber_Float_Inlineable(o, NULL);
}

PyObject *
PyNumber_ToBase(PyObject *n, int base)
{
    if (!(base == 2 || base == 8 || base == 10 || base == 16)) {
        PyErr_SetString(PyExc_SystemError,
                        "PyNumber_ToBase: base must be 2, 8, 10 or 16");
        return NULL;
    }
    PyObject *index = _PyNumber_Index(n);
    if (!index)
        return NULL;
    PyObject *res = _PyLong_Format(index, base);
    Py_DECREF(index);
    return res;
}


/* Operations on sequences */

int
PySequence_Check(PyObject *s)
{
    if (PyDict_Check(s))
        return 0;
    return Py_TYPE(s)->tp_as_sequence &&
        Py_TYPE(s)->tp_as_sequence->sq_item != NULL;
}

Py_ssize_t
_PySequence_Size_Inlineable(PyObject *s, struct _PyInterpreterFrame **inlined)
{
    if (s == NULL) {
        null_error();
        return -1;
    }

    PyTypeObject *tp = Py_TYPE(s);
    PySequenceMethods *m = tp->tp_as_sequence;
    if (m && m->sq_length) {
#ifndef NDEBUG
        struct _PyInterpreterFrame *frame = inlined ? *inlined : NULL;
#endif
        Py_ssize_t len;
        len = PyType_Call_sq_length_Inlineable(tp, s, inlined);
        assert(CHECKIMMEDIATESLOTRESULT(frame, inlined, s, len >= 0, "__len__"));
        return len;
    }

    if (tp->tp_as_mapping && tp->tp_as_mapping->mp_length) {
        type_error("%.200s is not a sequence", s);
        return -1;
    }
    type_error("object of type '%.200s' has no len()", s);
    return -1;
}

Py_ssize_t
PySequence_Size(PyObject *s)
{
    return _PySequence_Size_Inlineable(s, NULL);
}

#undef PySequence_Length
Py_ssize_t
PySequence_Length(PyObject *s)
{
    return PySequence_Size(s);
}
#define PySequence_Length PySequence_Size

PyObject *
PySequence_Concat(PyObject *s, PyObject *o)
{
    if (s == NULL || o == NULL) {
        return null_error();
    }

    PySequenceMethods *m = Py_TYPE(s)->tp_as_sequence;
    if (m && m->sq_concat) {
        PyObject *res = PyType_Call_sq_concat(Py_TYPE(s), s, o);
        assert(_Py_CheckSlotResult(s, "+", res != NULL));
        return res;
    }

    /* Instances of user classes defining an __add__() method only
       have an nb_add slot, not an sq_concat slot.      So we fall back
       to nb_add if both arguments appear to be sequences. */
    if (PySequence_Check(s) && PySequence_Check(o)) {
        PyObject *result = BINARY_OP1(s, o, &SlotDetails_nb_add, NULL, "+");
        if (result != Py_NotImplemented)
            return result;
        Py_DECREF(result);
    }
    return type_error("'%.200s' object can't be concatenated", s);
}

PyObject *
PySequence_Repeat(PyObject *o, Py_ssize_t count)
{
    if (o == NULL) {
        return null_error();
    }

    PySequenceMethods *m = Py_TYPE(o)->tp_as_sequence;
    if (m && m->sq_repeat) {
        PyObject *res = PyType_Call_sq_repeat(Py_TYPE(o), o, count);
        assert(_Py_CheckSlotResult(o, "*", res != NULL));
        return res;
    }

    /* Instances of user classes defining a __mul__() method only
       have an nb_multiply slot, not an sq_repeat slot. so we fall back
       to nb_multiply if o appears to be a sequence. */
    if (PySequence_Check(o)) {
        PyObject *n, *result;
        n = PyLong_FromSsize_t(count);
        if (n == NULL)
            return NULL;
        result = BINARY_OP1(o, n, &SlotDetails_nb_multiply, NULL, "*");
        Py_DECREF(n);
        if (result != Py_NotImplemented)
            return result;
        Py_DECREF(result);
    }
    return type_error("'%.200s' object can't be repeated", o);
}

PyObject *
PySequence_InPlaceConcat(PyObject *s, PyObject *o)
{
    if (s == NULL || o == NULL) {
        return null_error();
    }

    PySequenceMethods *m = Py_TYPE(s)->tp_as_sequence;
    if (m && m->sq_inplace_concat) {
        PyObject *res = PyType_Call_sq_inplace_concat(Py_TYPE(s), s, o);
        assert(_Py_CheckSlotResult(s, "+=", res != NULL));
        return res;
    }
    if (m && m->sq_concat) {
        PyObject *res = PyType_Call_sq_concat(Py_TYPE(s), s, o);
        assert(_Py_CheckSlotResult(s, "+", res != NULL));
        return res;
    }

    if (PySequence_Check(s) && PySequence_Check(o)) {
        PyObject *result = BINARY_IOP1(
            s, o,
            &SlotDetails_nb_inplace_add,
            &SlotDetails_nb_add,
            NULL, "+=");
        if (result != Py_NotImplemented)
            return result;
        Py_DECREF(result);
    }
    return type_error("'%.200s' object can't be concatenated", s);
}

PyObject *
PySequence_InPlaceRepeat(PyObject *o, Py_ssize_t count)
{
    if (o == NULL) {
        return null_error();
    }

    PySequenceMethods *m = Py_TYPE(o)->tp_as_sequence;
    if (m && m->sq_inplace_repeat) {
        PyObject *res = PyType_Call_sq_inplace_repeat(Py_TYPE(o), o, count);
        assert(_Py_CheckSlotResult(o, "*=", res != NULL));
        return res;
    }
    if (m && m->sq_repeat) {
        PyObject *res = PyType_Call_sq_repeat(Py_TYPE(o), o, count);
        assert(_Py_CheckSlotResult(o, "*", res != NULL));
        return res;
    }

    if (PySequence_Check(o)) {
        PyObject *n, *result;
        n = PyLong_FromSsize_t(count);
        if (n == NULL)
            return NULL;
        result = BINARY_IOP1(
            o, n,
            &SlotDetails_nb_inplace_multiply,
            &SlotDetails_nb_multiply,
            NULL, "*=");
        Py_DECREF(n);
        if (result != Py_NotImplemented)
            return result;
        Py_DECREF(result);
    }
    return type_error("'%.200s' object can't be repeated", o);
}

PyObject *
PySequence_GetItem(PyObject *s, Py_ssize_t i)
{
    if (s == NULL) {
        return null_error();
    }

    PySequenceMethods *m = Py_TYPE(s)->tp_as_sequence;
    if (m && m->sq_item) {
        if (i < 0) {
            if (m->sq_length) {
                Py_ssize_t l = PyType_Call_sq_length(Py_TYPE(s), s);
                assert(_Py_CheckSlotResult(s, "__len__", l >= 0));
                if (l < 0) {
                    return NULL;
                }
                i += l;
            }
        }
        PyObject *res = PyType_Call_sq_item(Py_TYPE(s), s, i);
        assert(_Py_CheckSlotResult(s, "__getitem__", res != NULL));
        return res;
    }

    if (Py_TYPE(s)->tp_as_mapping && Py_TYPE(s)->tp_as_mapping->mp_subscript) {
        return type_error("%.200s is not a sequence", s);
    }
    return type_error("'%.200s' object does not support indexing", s);
}

PyObject *
PySequence_GetSlice(PyObject *s, Py_ssize_t i1, Py_ssize_t i2)
{
    if (!s) {
        return null_error();
    }

    PyMappingMethods *mp = Py_TYPE(s)->tp_as_mapping;
    if (mp && mp->mp_subscript) {
        PyObject *slice = _PySlice_FromIndices(i1, i2);
        if (!slice) {
            return NULL;
        }
        PyObject *res = PyType_Call_mp_subscript(Py_TYPE(s), s, slice);
        assert(_Py_CheckSlotResult(s, "__getitem__", res != NULL));
        Py_DECREF(slice);
        return res;
    }

    return type_error("'%.200s' object is unsliceable", s);
}

int
PySequence_SetItem(PyObject *s, Py_ssize_t i, PyObject *o)
{
    if (s == NULL) {
        null_error();
        return -1;
    }

    PySequenceMethods *m = Py_TYPE(s)->tp_as_sequence;
    if (m && m->sq_ass_item) {
        if (i < 0) {
            if (m->sq_length) {
                Py_ssize_t l = PyType_Call_sq_length(Py_TYPE(s), s);
                assert(_Py_CheckSlotResult(s, "__len__", l >= 0));
                if (l < 0) {
                    return -1;
                }
                i += l;
            }
        }
        int res = PyType_Call_sq_ass_item(Py_TYPE(s), s, i, o);
        assert(_Py_CheckSlotResult(s, "__setitem__", res >= 0));
        return res;
    }

    if (Py_TYPE(s)->tp_as_mapping && Py_TYPE(s)->tp_as_mapping->mp_ass_subscript) {
        type_error("%.200s is not a sequence", s);
        return -1;
    }
    type_error("'%.200s' object does not support item assignment", s);
    return -1;
}

int
PySequence_DelItem(PyObject *s, Py_ssize_t i)
{
    if (s == NULL) {
        null_error();
        return -1;
    }

    PySequenceMethods *m = Py_TYPE(s)->tp_as_sequence;
    if (m && m->sq_ass_item) {
        if (i < 0) {
            if (m->sq_length) {
                Py_ssize_t l = PyType_Call_sq_length(Py_TYPE(s), s);
                assert(_Py_CheckSlotResult(s, "__len__", l >= 0));
                if (l < 0) {
                    return -1;
                }
                i += l;
            }
        }
        int res = PyType_Call_sq_ass_item(Py_TYPE(s), s, i, (PyObject *)NULL);
        assert(_Py_CheckSlotResult(s, "__delitem__", res >= 0));
        return res;
    }

    if (Py_TYPE(s)->tp_as_mapping && Py_TYPE(s)->tp_as_mapping->mp_ass_subscript) {
        type_error("%.200s is not a sequence", s);
        return -1;
    }
    type_error("'%.200s' object doesn't support item deletion", s);
    return -1;
}

int
PySequence_SetSlice(PyObject *s, Py_ssize_t i1, Py_ssize_t i2, PyObject *o)
{
    if (s == NULL) {
        null_error();
        return -1;
    }

    PyMappingMethods *mp = Py_TYPE(s)->tp_as_mapping;
    if (mp && mp->mp_ass_subscript) {
        PyObject *slice = _PySlice_FromIndices(i1, i2);
        if (!slice)
            return -1;
        int res = PyType_Call_mp_ass_subscript(Py_TYPE(s), s, slice, o);
        assert(_Py_CheckSlotResult(s, "__setitem__", res >= 0));
        Py_DECREF(slice);
        return res;
    }

    type_error("'%.200s' object doesn't support slice assignment", s);
    return -1;
}

int
PySequence_DelSlice(PyObject *s, Py_ssize_t i1, Py_ssize_t i2)
{
    if (s == NULL) {
        null_error();
        return -1;
    }

    PyMappingMethods *mp = Py_TYPE(s)->tp_as_mapping;
    if (mp && mp->mp_ass_subscript) {
        PyObject *slice = _PySlice_FromIndices(i1, i2);
        if (!slice) {
            return -1;
        }
        int res = PyType_Call_mp_ass_subscript(Py_TYPE(s), s, slice, NULL);
        assert(_Py_CheckSlotResult(s, "__delitem__", res >= 0));
        Py_DECREF(slice);
        return res;
    }
    type_error("'%.200s' object doesn't support slice deletion", s);
    return -1;
}

PyObject *
PySequence_Tuple(PyObject *v)
{
    PyObject *it;  /* iter(v) */

    if (v == NULL) {
        return null_error();
    }

    /* Special-case the common tuple and list cases, for efficiency. */
    if (PyTuple_CheckExact(v)) {
        /* Note that we can't know whether it's safe to return
           a tuple *subclass* instance as-is, hence the restriction
           to exact tuples here.  In contrast, lists always make
           a copy, so there's no need for exactness below. */
        return Py_NewRef(v);
    }
    if (PyList_CheckExact(v))
        return PyList_AsTuple(v);

    /* Get iterator. */
    it = PyObject_GetIter(v);
    if (it == NULL)
        return NULL;

    Py_ssize_t n;
    PyObject *buffer[8];
    for (n = 0; n < 8; n++) {
        PyObject *item = PyIter_Next(it);
        if (item == NULL) {
            if (PyErr_Occurred()) {
                goto fail;
            }
            Py_DECREF(it);
            return _PyTuple_FromArraySteal(buffer, n);
        }
        buffer[n] = item;
    }
    PyListObject *list = (PyListObject *)PyList_New(16);
    if (list == NULL) {
        goto fail;
    }
    assert(n == 8);
    Py_SET_SIZE(list, n);
    for (Py_ssize_t j = 0; j < n; j++) {
        PyList_SET_ITEM(list, j, buffer[j]);
    }
    for (;;) {
        PyObject *item = PyIter_Next(it);
        if (item == NULL) {
            if (PyErr_Occurred()) {
                Py_DECREF(list);
                Py_DECREF(it);
                return NULL;
            }
            break;
        }
        if (_PyList_AppendTakeRef(list, item) < 0) {
            Py_DECREF(list);
            Py_DECREF(it);
            return NULL;
        }
    }
    Py_DECREF(it);
    PyObject *res = _PyList_AsTupleAndClear(list);
    Py_DECREF(list);
    return res;
fail:
    Py_DECREF(it);
    while (n > 0) {
        n--;
        Py_DECREF(buffer[n]);
    }
    return NULL;
}

PyObject *
PySequence_List(PyObject *v)
{
    PyObject *result;  /* result list */
    PyObject *rv;          /* return value from PyList_Extend */

    if (v == NULL) {
        return null_error();
    }

    result = PyList_New(0);
    if (result == NULL)
        return NULL;

    rv = _PyList_Extend((PyListObject *)result, v);
    if (rv == NULL) {
        Py_DECREF(result);
        return NULL;
    }
    Py_DECREF(rv);
    return result;
}

PyObject *
PySequence_Fast(PyObject *v, const char *m)
{
    PyObject *it;

    if (v == NULL) {
        return null_error();
    }

    if (PyList_CheckExact(v) || PyTuple_CheckExact(v)) {
        return Py_NewRef(v);
    }

    it = PyObject_GetIter(v);
    if (it == NULL) {
        PyThreadState *tstate = _PyThreadState_GET();
        if (_PyErr_ExceptionMatches(tstate, PyExc_TypeError)) {
            _PyErr_SetString(tstate, PyExc_TypeError, m);
        }
        return NULL;
    }

    v = PySequence_List(it);
    Py_DECREF(it);

    return v;
}

/* Iterate over seq.  Result depends on the operation:
   PY_ITERSEARCH_COUNT:  -1 if error, else # of times obj appears in seq.
   PY_ITERSEARCH_INDEX:  0-based index of first occurrence of obj in seq;
    set ValueError and return -1 if none found; also return -1 on error.
   PY_ITERSEARCH_CONTAINS:  return 1 if obj in seq, else 0; -1 on error.
*/
Py_ssize_t
_PySequence_IterSearch(PyObject *seq, PyObject *obj, int operation)
{
    Py_ssize_t n;
    int wrapped;  /* for PY_ITERSEARCH_INDEX, true iff n wrapped around */
    PyObject *it;  /* iter(seq) */

    if (seq == NULL || obj == NULL) {
        null_error();
        return -1;
    }

    it = PyObject_GetIter(seq);
    if (it == NULL) {
        if (PyErr_ExceptionMatches(PyExc_TypeError)) {
            if (operation == PY_ITERSEARCH_CONTAINS) {
                type_error(
                    "argument of type '%.200s' is not a container or iterable",
                    seq
                    );
            }
            else {
                type_error("argument of type '%.200s' is not iterable", seq);
            }
        }
        return -1;
    }

    n = wrapped = 0;
    for (;;) {
        int cmp;
        PyObject *item = PyIter_Next(it);
        if (item == NULL) {
            if (PyErr_Occurred())
                goto Fail;
            break;
        }

        cmp = PyObject_RichCompareBool(item, obj, Py_EQ);
        Py_DECREF(item);
        if (cmp < 0)
            goto Fail;
        if (cmp > 0) {
            switch (operation) {
            case PY_ITERSEARCH_COUNT:
                if (n == PY_SSIZE_T_MAX) {
                    PyErr_SetString(PyExc_OverflowError,
                           "count exceeds C integer size");
                    goto Fail;
                }
                ++n;
                break;

            case PY_ITERSEARCH_INDEX:
                if (wrapped) {
                    PyErr_SetString(PyExc_OverflowError,
                           "index exceeds C integer size");
                    goto Fail;
                }
                goto Done;

            case PY_ITERSEARCH_CONTAINS:
                n = 1;
                goto Done;

            default:
                Py_UNREACHABLE();
            }
        }

        if (operation == PY_ITERSEARCH_INDEX) {
            if (n == PY_SSIZE_T_MAX)
                wrapped = 1;
            ++n;
        }
    }

    if (operation != PY_ITERSEARCH_INDEX)
        goto Done;

    PyErr_SetString(PyExc_ValueError,
                    "sequence.index(x): x not in sequence");
    /* fall into failure code */
Fail:
    n = -1;
    /* fall through */
Done:
    Py_DECREF(it);
    return n;

}

/* Return # of times o appears in s. */
Py_ssize_t
PySequence_Count(PyObject *s, PyObject *o)
{
    return _PySequence_IterSearch(s, o, PY_ITERSEARCH_COUNT);
}

/* Return -1 if error; 1 if ob in seq; 0 if ob not in seq.
 * Use sq_contains if possible, else defer to _PySequence_IterSearch().
 */
int
PySequence_Contains(PyObject *seq, PyObject *ob)
{
    PySequenceMethods *sqm = Py_TYPE(seq)->tp_as_sequence;
    if (sqm != NULL && sqm->sq_contains != NULL) {
        int res = PyType_Call_sq_contains(Py_TYPE(seq), seq, ob);
        assert(_Py_CheckSlotResult(seq, "__contains__", res >= 0));
        return res;
    }
    Py_ssize_t result = _PySequence_IterSearch(seq, ob, PY_ITERSEARCH_CONTAINS);
    return Py_SAFE_DOWNCAST(result, Py_ssize_t, int);
}

/* Backwards compatibility */
#undef PySequence_In
int
PySequence_In(PyObject *w, PyObject *v)
{
    return PySequence_Contains(w, v);
}

Py_ssize_t
PySequence_Index(PyObject *s, PyObject *o)
{
    return _PySequence_IterSearch(s, o, PY_ITERSEARCH_INDEX);
}

/* Operations on mappings */

int
PyMapping_Check(PyObject *o)
{
    return o && Py_TYPE(o)->tp_as_mapping &&
        Py_TYPE(o)->tp_as_mapping->mp_subscript;
}

Py_ssize_t
_PyMapping_Size_Inlineable(PyObject *o, struct _PyInterpreterFrame **inlined)
{
    if (o == NULL) {
        null_error();
        return -1;
    }

    PyTypeObject *tp = Py_TYPE(o);
    PyMappingMethods *m = tp->tp_as_mapping;
    if (m && m->mp_length) {
#ifndef NDEBUG
        struct _PyInterpreterFrame *frame = inlined ? *inlined : NULL;
#endif
        Py_ssize_t len = PyType_Call_mp_length_Inlineable(tp, o, inlined);
        assert(CHECKIMMEDIATESLOTRESULT(frame, inlined, o, len >= 0, "__len__"));
        return len;
    }

    if (tp->tp_as_sequence && tp->tp_as_sequence->sq_length) {
        type_error("%.200s is not a mapping", o);
        return -1;
    }
    /* PyMapping_Size() can be called from PyObject_Size(). */
    type_error("object of type '%.200s' has no len()", o);
    return -1;
}

Py_ssize_t
PyMapping_Size(PyObject *o)
{
    return _PyMapping_Size_Inlineable(o, NULL);
}

#undef PyMapping_Length
Py_ssize_t
PyMapping_Length(PyObject *o)
{
    return PyMapping_Size(o);
}
#define PyMapping_Length PyMapping_Size

PyObject *
PyMapping_GetItemString(PyObject *o, const char *key)
{
    PyObject *okey, *r;

    if (key == NULL) {
        return null_error();
    }

    okey = PyUnicode_FromString(key);
    if (okey == NULL)
        return NULL;
    r = PyObject_GetItem(o, okey);
    Py_DECREF(okey);
    return r;
}

int
PyMapping_GetOptionalItemString(PyObject *obj, const char *key, PyObject **result)
{
    if (key == NULL) {
        *result = NULL;
        null_error();
        return -1;
    }
    PyObject *okey = PyUnicode_FromString(key);
    if (okey == NULL) {
        *result = NULL;
        return -1;
    }
    int rc = PyMapping_GetOptionalItem(obj, okey, result);
    Py_DECREF(okey);
    return rc;
}

int
PyMapping_SetItemString(PyObject *o, const char *key, PyObject *value)
{
    PyObject *okey;
    int r;

    if (key == NULL) {
        null_error();
        return -1;
    }

    okey = PyUnicode_FromString(key);
    if (okey == NULL)
        return -1;
    r = PyObject_SetItem(o, okey, value);
    Py_DECREF(okey);
    return r;
}

int
PyMapping_HasKeyStringWithError(PyObject *obj, const char *key)
{
    PyObject *res;
    int rc = PyMapping_GetOptionalItemString(obj, key, &res);
    Py_XDECREF(res);
    return rc;
}

int
PyMapping_HasKeyWithError(PyObject *obj, PyObject *key)
{
    PyObject *res;
    int rc = PyMapping_GetOptionalItem(obj, key, &res);
    Py_XDECREF(res);
    return rc;
}

int
PyMapping_HasKeyString(PyObject *obj, const char *key)
{
    PyObject *value;
    int rc;
    if (obj == NULL) {
        // For backward compatibility.
        // PyMapping_GetOptionalItemString() crashes if obj is NULL.
        null_error();
        rc = -1;
    }
    else {
        rc = PyMapping_GetOptionalItemString(obj, key, &value);
    }
    if (rc < 0) {
        PyErr_FormatUnraisable(
            "Exception ignored in PyMapping_HasKeyString(); consider using "
            "PyMapping_HasKeyStringWithError(), "
            "PyMapping_GetOptionalItemString() or PyMapping_GetItemString()");
        return 0;
    }
    Py_XDECREF(value);
    return rc;
}

int
PyMapping_HasKey(PyObject *obj, PyObject *key)
{
    PyObject *value;
    int rc;
    if (obj == NULL || key == NULL) {
        // For backward compatibility.
        // PyMapping_GetOptionalItem() crashes if any of them is NULL.
        null_error();
        rc = -1;
    }
    else {
        rc = PyMapping_GetOptionalItem(obj, key, &value);
    }
    if (rc < 0) {
        PyErr_FormatUnraisable(
            "Exception ignored in PyMapping_HasKey(); consider using "
            "PyMapping_HasKeyWithError(), "
            "PyMapping_GetOptionalItem() or PyObject_GetItem()");
        return 0;
    }
    Py_XDECREF(value);
    return rc;
}

/* This function is quite similar to PySequence_Fast(), but specialized to be
   a helper for PyMapping_Keys(), PyMapping_Items() and PyMapping_Values().
 */
static PyObject *
method_output_as_list(PyObject *o, PyObject *meth)
{
    PyObject *it, *result, *meth_output;

    assert(o != NULL);
    meth_output = PyObject_CallMethodNoArgs(o, meth);
    if (meth_output == NULL || PyList_CheckExact(meth_output)) {
        return meth_output;
    }
    it = PyObject_GetIter(meth_output);
    if (it == NULL) {
        PyThreadState *tstate = _PyThreadState_GET();
        if (_PyErr_ExceptionMatches(tstate, PyExc_TypeError)) {
            _PyErr_Format(tstate, PyExc_TypeError,
                          "%.200s.%U() returned a non-iterable (type %.200s)",
                          Py_TYPE(o)->tp_name,
                          meth,
                          Py_TYPE(meth_output)->tp_name);
        }
        Py_DECREF(meth_output);
        return NULL;
    }
    Py_DECREF(meth_output);
    result = PySequence_List(it);
    Py_DECREF(it);
    return result;
}

PyObject *
PyMapping_Keys(PyObject *o)
{
    if (o == NULL) {
        return null_error();
    }
    if (PyDict_CheckExact(o)) {
        return PyDict_Keys(o);
    }
    return method_output_as_list(o, &_Py_ID(keys));
}

PyObject *
PyMapping_Items(PyObject *o)
{
    if (o == NULL) {
        return null_error();
    }
    if (PyDict_CheckExact(o)) {
        return PyDict_Items(o);
    }
    return method_output_as_list(o, &_Py_ID(items));
}

PyObject *
PyMapping_Values(PyObject *o)
{
    if (o == NULL) {
        return null_error();
    }
    if (PyDict_CheckExact(o)) {
        return PyDict_Values(o);
    }
    return method_output_as_list(o, &_Py_ID(values));
}

/* isinstance(), issubclass() */

/* abstract_get_bases() has logically 4 return states:
 *
 * 1. getattr(cls, '__bases__') could raise an AttributeError
 * 2. getattr(cls, '__bases__') could raise some other exception
 * 3. getattr(cls, '__bases__') could return a tuple
 * 4. getattr(cls, '__bases__') could return something other than a tuple
 *
 * Only state #3 is a non-error state and only it returns a non-NULL object
 * (it returns the retrieved tuple).
 *
 * Any raised AttributeErrors are masked by clearing the exception and
 * returning NULL.  If an object other than a tuple comes out of __bases__,
 * then again, the return value is NULL.  So yes, these two situations
 * produce exactly the same results: NULL is returned and no error is set.
 *
 * If some exception other than AttributeError is raised, then NULL is also
 * returned, but the exception is not cleared.  That's because we want the
 * exception to be propagated along.
 *
 * Callers are expected to test for PyErr_Occurred() when the return value
 * is NULL to decide whether a valid exception should be propagated or not.
 * When there's no exception to propagate, it's customary for the caller to
 * set a TypeError.
 */
static PyObject *
abstract_get_bases(PyObject *cls)
{
    PyObject *bases;

    (void)PyObject_GetOptionalAttr(cls, &_Py_ID(__bases__), &bases);
    if (bases != NULL && !PyTuple_Check(bases)) {
        Py_DECREF(bases);
        return NULL;
    }
    return bases;
}


_PY_ENSURE_COSTACK_HEADROOM_FOR_FN2_A(static, int, abstract_issubclass, PyObject *, PyObject *)
static int
abstract_issubclass(PyObject *derived, PyObject *cls)
{
    _PY_ENSURE_COSTACK_HEADROOM_FOR_FN2_B((PyErr_NoMemory(), -1), int, abstract_issubclass, derived, cls)
    PyObject *bases = NULL;
    Py_ssize_t i, n;
    int r = 0;

    while (1) {
        if (derived == cls) {
            Py_XDECREF(bases); /* See below comment */
            return 1;
        }
        /* Use XSETREF to drop bases reference *after* finishing with
           derived; bases might be the only reference to it.
           XSETREF is used instead of SETREF, because bases is NULL on the
           first iteration of the loop.
        */
        Py_XSETREF(bases, abstract_get_bases(derived));
        if (bases == NULL) {
            if (PyErr_Occurred())
                return -1;
            return 0;
        }
        n = PyTuple_GET_SIZE(bases);
        if (n == 0) {
            Py_DECREF(bases);
            return 0;
        }
        /* Avoid recursivity in the single inheritance case */
        if (n == 1) {
            derived = PyTuple_GET_ITEM(bases, 0);
            continue;
        }
        break;
    }
    assert(n >= 2);
    if (_Py_EnterRecursiveCall(" in __issubclass__")) {
        Py_DECREF(bases);
        return -1;
    }
    for (i = 0; i < n; i++) {
        r = abstract_issubclass(PyTuple_GET_ITEM(bases, i), cls);
        if (r != 0) {
            break;
        }
    }
    _Py_LeaveRecursiveCall();
    Py_DECREF(bases);
    return r;
}

static int
check_class(PyObject *cls, const char *error)
{
    PyObject *bases = abstract_get_bases(cls);
    if (bases == NULL) {
        /* Do not mask errors. */
        PyThreadState *tstate = _PyThreadState_GET();
        if (!_PyErr_Occurred(tstate)) {
            _PyErr_SetString(tstate, PyExc_TypeError, error);
        }
        return 0;
    }
    Py_DECREF(bases);
    return -1;
}

static int
object_isinstance(PyObject *inst, PyObject *cls)
{
    PyObject *icls;
    int retval;
    if (PyType_Check(cls)) {
        retval = PyObject_TypeCheck(inst, (PyTypeObject *)cls);
        if (retval == 0) {
            retval = PyObject_GetOptionalAttr(inst, &_Py_ID(__class__), &icls);
            if (icls != NULL) {
                if (icls != (PyObject *)(Py_TYPE(inst)) && PyType_Check(icls)) {
                    retval = PyType_IsSubtype(
                        (PyTypeObject *)icls,
                        (PyTypeObject *)cls);
                }
                else {
                    retval = 0;
                }
                Py_DECREF(icls);
            }
        }
    }
    else {
        if (!check_class(cls,
            "isinstance() arg 2 must be a type, a tuple of types, or a union"))
            return -1;
        retval = PyObject_GetOptionalAttr(inst, &_Py_ID(__class__), &icls);
        if (icls != NULL) {
            retval = abstract_issubclass(icls, cls);
            Py_DECREF(icls);
        }
    }

    return retval;
}

_PY_ENSURE_COSTACK_HEADROOM_FOR_FN3_A(static, int, object_recursive_isinstance, PyThreadState *, PyObject *, PyObject *)
static int
object_recursive_isinstance(PyThreadState *tstate, PyObject *inst, PyObject *cls)
{
    _PY_ENSURE_COSTACK_HEADROOM_FOR_FN3_B((PyErr_NoMemory(), -1), int, object_recursive_isinstance, tstate, inst, cls)

    /* Quick test for an exact match */
    if (Py_IS_TYPE(inst, (PyTypeObject *)cls)) {
        return 1;
    }

    /* We know what type's __instancecheck__ does. */
    if (PyType_CheckExact(cls)) {
        return object_isinstance(inst, cls);
    }

    if (_PyUnion_Check(cls)) {
        cls = _Py_union_args(cls);
    }

    if (PyTuple_Check(cls)) {
        /* Not a general sequence -- that opens up the road to
           recursion and stack overflow. */
        if (_Py_EnterRecursiveCallTstate(tstate, " in __instancecheck__")) {
            return -1;
        }
        Py_ssize_t n = PyTuple_GET_SIZE(cls);
        int r = 0;
        for (Py_ssize_t i = 0; i < n; ++i) {
            PyObject *item = PyTuple_GET_ITEM(cls, i);
            r = object_recursive_isinstance(tstate, inst, item);
            if (r != 0) {
                /* either found it, or got an error */
                break;
            }
        }
        _Py_LeaveRecursiveCallTstate(tstate);
        return r;
    }

    PyObject *checker = _PyObject_LookupSpecial(cls, &_Py_ID(__instancecheck__));
    if (checker != NULL) {
        if (_Py_EnterRecursiveCallTstate(tstate, " in __instancecheck__")) {
            Py_DECREF(checker);
            return -1;
        }

        PyObject *res = PyObject_CallOneArg(checker, inst);
        _Py_LeaveRecursiveCallTstate(tstate);
        Py_DECREF(checker);

        if (res == NULL) {
            return -1;
        }
        int ok = PyObject_IsTrue(res);
        Py_DECREF(res);

        return ok;
    }
    else if (_PyErr_Occurred(tstate)) {
        return -1;
    }

    /* cls has no __instancecheck__() method */
    return object_isinstance(inst, cls);
}


int
PyObject_IsInstance(PyObject *inst, PyObject *cls)
{
    PyThreadState *tstate = _PyThreadState_GET();
    return object_recursive_isinstance(tstate, inst, cls);
}


static  int
recursive_issubclass(PyObject *derived, PyObject *cls)
{
    if (PyType_Check(cls) && PyType_Check(derived)) {
        /* Fast path (non-recursive) */
        return PyType_IsSubtype((PyTypeObject *)derived, (PyTypeObject *)cls);
    }
    if (!check_class(derived,
                     "issubclass() arg 1 must be a class"))
        return -1;

    if (!_PyUnion_Check(cls) && !check_class(cls,
                            "issubclass() arg 2 must be a class,"
                            " a tuple of classes, or a union")) {
        return -1;
    }

    return abstract_issubclass(derived, cls);
}

_PY_ENSURE_COSTACK_HEADROOM_FOR_FN3_A(static, int, object_issubclass, PyThreadState *, PyObject *, PyObject *)
static int
object_issubclass(PyThreadState *tstate, PyObject *derived, PyObject *cls)
{
    _PY_ENSURE_COSTACK_HEADROOM_FOR_FN3_B((PyErr_NoMemory(), -1), int, object_issubclass, tstate, derived, cls)
    PyObject *checker;

    /* We know what type's __subclasscheck__ does. */
    if (PyType_CheckExact(cls)) {
        /* Quick test for an exact match */
        if (derived == cls)
            return 1;
        return recursive_issubclass(derived, cls);
    }

    if (_PyUnion_Check(cls)) {
        cls = _Py_union_args(cls);
    }

    if (PyTuple_Check(cls)) {

        if (_Py_EnterRecursiveCallTstate(tstate, " in __subclasscheck__")) {
            return -1;
        }
        Py_ssize_t n = PyTuple_GET_SIZE(cls);
        int r = 0;
        for (Py_ssize_t i = 0; i < n; ++i) {
            PyObject *item = PyTuple_GET_ITEM(cls, i);
            r = object_issubclass(tstate, derived, item);
            if (r != 0)
                /* either found it, or got an error */
                break;
        }
        _Py_LeaveRecursiveCallTstate(tstate);
        return r;
    }

    checker = _PyObject_LookupSpecial(cls, &_Py_ID(__subclasscheck__));
    if (checker != NULL) {
        int ok = -1;
        if (_Py_EnterRecursiveCallTstate(tstate, " in __subclasscheck__")) {
            Py_DECREF(checker);
            return ok;
        }
        PyObject *res = PyObject_CallOneArg(checker, derived);
        _Py_LeaveRecursiveCallTstate(tstate);
        Py_DECREF(checker);
        if (res != NULL) {
            ok = PyObject_IsTrue(res);
            Py_DECREF(res);
        }
        return ok;
    }
    else if (_PyErr_Occurred(tstate)) {
        return -1;
    }

    /* Can be reached when infinite recursion happens. */
    return recursive_issubclass(derived, cls);
}


int
PyObject_IsSubclass(PyObject *derived, PyObject *cls)
{
    PyThreadState *tstate = _PyThreadState_GET();
    return object_issubclass(tstate, derived, cls);
}


int
_PyObject_RealIsInstance(PyObject *inst, PyObject *cls)
{
    return object_isinstance(inst, cls);
}

int
_PyObject_RealIsSubclass(PyObject *derived, PyObject *cls)
{
    return recursive_issubclass(derived, cls);
}


PyObject *
PyObject_GetIter(PyObject *o)
{
    PyTypeObject *t = Py_TYPE(o);
    getiterfunc f;

    f = t->tp_iter;
    if (f == NULL) {
        if (PySequence_Check(o))
            return PySeqIter_New(o);
        return type_error("'%.200s' object is not iterable", o);
    }
    else {
        PyObject *res = PyType_Call_tp_iter(t, o);
        if (res != NULL && !PyIter_Check(res)) {
            PyErr_Format(PyExc_TypeError,
                         "iter() returned non-iterator "
                         "of type '%.100s'",
                         Py_TYPE(res)->tp_name);
            Py_SETREF(res, NULL);
        }
        return res;
    }
}

PyObject *
PyObject_GetAIter(PyObject *o) {
    PyTypeObject *t = Py_TYPE(o);

    if (t->tp_as_async == NULL || t->tp_as_async->am_aiter == NULL) {
        return type_error("'%.200s' object is not an async iterable", o);
    }
    PyObject *it = PyType_Call_am_aiter(t, o);
    if (it != NULL && !PyAIter_Check(it)) {
        PyErr_Format(PyExc_TypeError,
                     "aiter() returned not an async iterator of type '%.100s'",
                     Py_TYPE(it)->tp_name);
        Py_SETREF(it, NULL);
    }
    return it;
}

int
PyIter_Check(PyObject *obj)
{
    PyTypeObject *tp = Py_TYPE(obj);
    return (tp->tp_iternext != NULL &&
            tp->tp_iternext != &_PyObject_NextNotImplemented);
}

int
PyAIter_Check(PyObject *obj)
{
    PyTypeObject *tp = Py_TYPE(obj);
    return (tp->tp_as_async != NULL &&
            tp->tp_as_async->am_anext != NULL &&
            tp->tp_as_async->am_anext != &_PyObject_NextNotImplemented);
}

static int
iternext(PyObject *iter, PyObject **item)
{
    if ((*item = PyType_Call_tp_iternext(Py_TYPE(iter), iter))) {
        return 1;
    }

    PyThreadState *tstate = _PyThreadState_GET();
    /* When the iterator is exhausted it must return NULL;
     * a StopIteration exception may or may not be set. */
    if (!_PyErr_Occurred(tstate)) {
        return 0;
    }
    if (_PyErr_ExceptionMatches(tstate, PyExc_StopIteration)) {
        _PyErr_Clear(tstate);
        return 0;
    }

    /* Error case: an exception (different than StopIteration) is set. */
    return -1;
}

/* Return 1 and set 'item' to the next item of 'iter' on success.
 * Return 0 and set 'item' to NULL when there are no remaining values.
 * Return -1, set 'item' to NULL and set an exception on error.
 */
int
PyIter_NextItem(PyObject *iter, PyObject **item)
{
    assert(iter != NULL);
    assert(item != NULL);

    if (Py_TYPE(iter)->tp_iternext == NULL) {
        *item = NULL;
        PyErr_Format(PyExc_TypeError, "expected an iterator, got '%T'", iter);
        return -1;
    }

    return iternext(iter, item);
}

/* Return next item.
 *
 * If an error occurs, return NULL.  PyErr_Occurred() will be true.
 * If the iteration terminates normally, return NULL and clear the
 * PyExc_StopIteration exception (if it was set).  PyErr_Occurred()
 * will be false.
 * Else return the next object.  PyErr_Occurred() will be false.
 */
PyObject *
PyIter_Next(PyObject *iter)
{
    PyObject *item;
    (void)iternext(iter, &item);
    return item;
}

PySendResult
PyIter_Send(PyObject *iter, PyObject *arg, PyObject **result)
{
    assert(arg != NULL);
    assert(result != NULL);
    if (Py_TYPE(iter)->tp_as_async && Py_TYPE(iter)->tp_as_async->am_send) {
        PySendResult res = PyType_Call_am_send(Py_TYPE(iter), iter, arg, result);
        assert(_Py_CheckSlotResult(iter, "am_send", res != PYGEN_ERROR));
        return res;
    }
    if (arg == Py_None && PyIter_Check(iter)) {
        *result = PyType_Call_tp_iternext(Py_TYPE(iter), iter);
    }
    else {
        *result = PyObject_CallMethodOneArg(iter, &_Py_ID(send), arg);
    }
    if (*result != NULL) {
        return PYGEN_NEXT;
    }
    if (_PyGen_FetchStopIterationValue(result) == 0) {
        return PYGEN_RETURN;
    }
    return PYGEN_ERROR;
}
