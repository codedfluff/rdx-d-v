/* xml.h - reading XML one piece after the other: elements, their attributes,
   text. For the files of office programs: no DTDs, no name spaces (the part
   of a name before its colon is left out). */
#pragma once
#include "rdx.h"

enum { XML_END, XML_OPEN, XML_CLOSE, XML_TEXT }; /* <a/> gives an XML_OPEN and an XML_CLOSE */
typedef struct {
    const char *at, *end;
    char name[64];              /* of the element that was opened or closed */
    const char *attributes, *attributes_end;
    const char *text;           /* XML_TEXT, as it stands in the file (xml_plain) */
    size_t text_len;
    int empty, depth;           /* depth: how many elements are open */
} Xml;

void xml_begin(Xml *x, const void *data, size_t len);
int xml_next(Xml *x);
int xml_is(const Xml *x, const char *name);
/* An attribute's value, &amp; and the like made plain. 1 if there is one
   ("r:id": with the part before the colon, "id": whatever that is). */
int xml_attribute(const Xml *x, const char *name, char *out, size_t max);
int xml_number(const Xml *x, const char *name, int otherwise);
/* Text with &amp; and the like made plain; its length. out has room for len + 1 bytes. */
size_t xml_plain(const char *in, size_t len, char *out);
/* After an XML_OPEN: go on to where that element ends. */
void xml_skip(Xml *x);

/* Writing: a text that grows. */
typedef struct { char *s; size_t len, room; int failed; } XmlOut;
void xml_put(XmlOut *o, const char *format, ...); /* as printf */
void xml_escaped(XmlOut *o, const char *text);    /* with & < > " as &amp; ... */
