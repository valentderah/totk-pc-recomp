// Local edits of the four SHA-256-identified Sequence graphs in resume_overlay (AINB 0x407).
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint32_t seq_u32(const uint8_t *p) { uint32_t v; memcpy(&v,p,4); return v; }
static void seq_set(uint8_t *p, uint32_t v) { memcpy(p,&v,4); }
static uint8_t *seq_node(uint8_t *b, unsigned i) { return b+0x74+24*seq_u32(b+12)+60*i; }
static uint8_t *seq_body(uint8_t *b, unsigned i) { return b+seq_u32(seq_node(b,i)+20); }
// After the parameter ranges are ten (count,first) pairs for the node's outgoing connections.
static uint8_t *seq_plug(uint8_t *b, unsigned node, unsigned kind, unsigned slot) {
    uint8_t *groups=seq_body(b,node)+144;
    return b+seq_u32(groups+20+4*(groups[2*kind+1]+slot));
}
static uint32_t seq_string(uint8_t *b, size_t *end, const char *name) {
    size_t off=*end, n=strlen(name)+1;
    memcpy(b+off,name,n); *end+=n;
    return (uint32_t)(off-seq_u32(b+0x24));
}
static void seq_action(uint8_t *b, unsigned i, uint32_t name, uint32_t hash) {
    uint8_t *node=seq_node(b,i);
    node[6]=0;
    seq_set(node+8,name); seq_set(node+12,hash);
    memset(seq_body(b,i),0,164); // no parameters, properties or links
}

enum { RESUME_BEFORE, RESUME_TITLE, RESUME_TITLE_140, RESUME_SELECTOR };
#define RESUME_MODULE "RecompAutoContinue.module"
static uint8_t *resume_sequence(unsigned which, const uint8_t *stock, size_t size, size_t *length) {
    // All callers have checked the complete source hash. At most two names are appended to its string pool.
    uint8_t *b=malloc(size+128);
    if (!b) return NULL;
    memcpy(b,stock,size);
    size_t end=size;
    enum { CHILD=2, TRANSITION=3 };
    if (which == RESUME_BEFORE) {
        seq_set(seq_plug(b,0,CHILD,1),4);   // initialize the field without opening the title backdrop
        seq_action(b,12,seq_string(b,&end,"SeqExecuteWaitCreateTerrainSystem"),0x00972935);
        seq_set(seq_plug(b,11,CHILD,0),12);
        seq_set(seq_plug(b,11,CHILD,1),25);
        seq_body(b,21)[144+2*CHILD]=1;
        seq_body(b,22)[144+2*CHILD]=1;
    } else if (which == RESUME_SELECTOR) {
        // Retry already selects the latest slot and writes it to CaptionData.SelectedSavePathIndex.
        // Expose just that operation after the caption manager is ready.
        seq_set(b+8,seq_string(b,&end,RESUME_MODULE));
        seq_action(b,16,seq_string(b,&end,"SeqExecuteWaitCaptionMgrStable"),0x4f005bf1);
        seq_set(seq_plug(b,2,CHILD,0),16);
        seq_set(seq_plug(b,2,CHILD,1),14);
        seq_body(b,2)[144+2*CHILD]=2;
    } else {
        // The title retains its native save test, pause and transition into TitleToMainWithLoadSave.
        uint32_t name=seq_string(b,&end,RESUME_MODULE), file=seq_string(b,&end,RESUME_MODULE ".ainb");
        uint8_t *module=seq_node(b,24);
        module[6]=seq_node(b,36)[6];   // an ordinary child module, like CloseTitle
        seq_set(module+8,name); seq_set(module+12,0x85a650bc);
        memset(seq_body(b,24),0,164);
        uint8_t *modules=b+seq_u32(b+0x5c);
        for (unsigned i=0;i<seq_u32(modules);++i) {
            uint8_t *path=modules+4+12*i;
            if (!strcmp((char *)b+seq_u32(b+0x24)+seq_u32(path),"Amiibo.module.ainb")) seq_set(path,file);
        }
        seq_set(seq_plug(b,3,CHILD,0),39);
        seq_set(seq_plug(b,3,CHILD,1),24);
        uint8_t *branch=seq_plug(b,3,CHILD,2);
        memcpy(branch,seq_plug(b,44,TRANSITION,0),8); seq_set(branch,44);
        uint8_t *groups=seq_body(b,3)+144;
        groups[2*CHILD]=2; groups[2*TRANSITION]=1; groups[2*TRANSITION+1]=2;
        uint8_t *ints=b+seq_u32(b+seq_u32(b+0x2c));
        seq_set(ints+12*seq_u32(seq_body(b,11))+8,0); // CalculateTiming: evaluate the save test on entry
    }
    *length=end;
    return b;
}
