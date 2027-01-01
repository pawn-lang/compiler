/*  Pawn compiler - Recursive descend expresion parser
 *
 *  Copyright (c) ITB CompuPhase, 1997-2005
 *
 *  This software is provided "as-is", without any express or implied warranty.
 *  In no event will the authors be held liable for any damages arising from
 *  the use of this software.
 *
 *  Permission is granted to anyone to use this software for any purpose,
 *  including commercial applications, and to alter it and redistribute it
 *  freely, subject to the following restrictions:
 *
 *  1.  The origin of this software must not be misrepresented; you must not
 *      claim that you wrote the original software. If you use this software in
 *      a product, an acknowledgment in the product documentation would be
 *      appreciated but is not required.
 *  2.  Altered source versions must be plainly marked as such, and must not be
 *      misrepresented as being the original software.
 *  3.  This notice may not be removed or altered from any source distribution.
 *
 *  Version: $Id: sc3.c 3660 2006-11-05 13:05:09Z thiadmer $
 */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>     /* for _MAX_PATH */
#include <string.h>
#if defined FORTIFY
  #include <alloc/fortify.h>
#endif
#include "sc.h"

static int skim(int *opstr,void (*testfunc)(int),int dropval,int endval,
                int (*hier)(value*),value *lval);
static void dropout(int lvalue,void (*testfunc)(int val),int exit1,value *lval);
static int plnge(int *opstr,int opoff,int (*hier)(value *lval),value *lval,
                 char *forcetag,int chkbitwise);
static int plnge1(int (*hier)(value *lval),value *lval);
static void plnge2(void (*oper)(void),
                   int (*hier)(value *lval),
                   value *lval1,value *lval2);
static cell calc(cell left,void (*oper)(),cell right,char *boolresult);
static int hier14(value *lval);
static int hier13(value *lval);
static int hier12(value *lval);
static int hier11(value *lval);
static int hier10(value *lval);
static int hier9(value *lval);
static int hier8(value *lval);
static int hier7(value *lval);
static int hier6(value *lval);
static int hier5(value *lval);
static int hier4(value *lval);
static int hier3(value *lval);
static int hier2(value *lval);
static int hier1(value *lval1);
static int primary(value *lval);
static void clear_value(value *lval);
static void callfunction(symbol *sym,value *lval_result,int matchparanthesis);
static void call_slice_rt(const char *funcname, int nargs)
{
  symbol *rtsym = findglb(funcname, sGLOBAL);
  pushval((cell)nargs * sizeof(cell));
  if (rtsym != NULL && rtsym->ident == iFUNCTN) {
    ffcall(rtsym, NULL, nargs);
    if (sc_status != statSKIP)
      markusage(rtsym, uREAD);
  } /* if */
}

static void emit_json_wrap(value *v)
{
  sc_need_slice_rt = TRUE;
  sc_need_json_rt = TRUE;
  if (v->strict_type == stJSON)
    return;
  if (v->is_string) {
    pushreg(sPRI);
    call_slice_rt("__json_str", 1);
    return;
  }
  if (v->ident == iARRAY || v->ident == iREFARRAY) {
    pushreg(sPRI);
    call_slice_rt("__json_cstr", 1);
    return;
  }
  {
    int inf = infer_expr_strict_type(v->strict_type, v->tag, v->ident, v->is_string);
    pushreg(sPRI);
    if (inf == stFLOAT)
      call_slice_rt("__json_float", 1);
    else if (inf == stBOOL)
      call_slice_rt("__json_bool", 1);
    else
      call_slice_rt("__json_int", 1);
  }
}

static void emit_json_unbox_sc3(int target_stype)
{
  sc_need_slice_rt = TRUE;
  sc_need_json_rt = TRUE;
  switch (target_stype) {
  case stINT:
    pushreg(sPRI);
    call_slice_rt("__json_to_int", 1);
    break;
  case stFLOAT:
    pushreg(sPRI);
    call_slice_rt("__json_to_float", 1);
    break;
  case stBOOL:
    pushreg(sPRI);
    call_slice_rt("__json_to_bool", 1);
    break;
  case stSTRING:
    pushreg(sPRI);
    call_slice_rt("__json_to_str", 1);
    break;
  default:
    break;
  }
}
static int dbltest(void (*oper)(),value *lval1,value *lval2);
static int commutative(void (*oper)());
static int constant(value *lval);

static char lastsymbol[sNAMEMAX+1]; /* name of last function/variable */
static int bitwise_opercount;   /* count of bitwise operators in an expression */
static int decl_heap=0;
static int sc_method_has_this=FALSE;
static class_info_t *sc_vdisp_cls=NULL;
static const char *sc_vdisp_method=NULL;

/* Function addresses of binary operators for signed operations */
static void (*op1[17])(void) = {
  os_mult,os_div,os_mod,        /* hier3, index 0 */
  ob_add,ob_sub,                /* hier4, index 3 */
  ob_sal,os_sar,ou_sar,         /* hier5, index 5 */
  ob_and,                       /* hier6, index 8 */
  ob_xor,                       /* hier7, index 9 */
  ob_or,                        /* hier8, index 10 */
  os_le,os_ge,os_lt,os_gt,      /* hier9, index 11 */
  ob_eq,ob_ne,                  /* hier10, index 15 */
};
/* These two functions are defined because the functions inc() and dec() in
 * SC4.C have a different prototype than the other code generation functions.
 * The arrays for user-defined functions use the function pointers for
 * identifying what kind of operation is requested; these functions must all
 * have the same prototype. As inc() and dec() are special cases already, it
 * is simplest to add two "do-nothing" functions.
 */
static void user_inc(void) {}
static void user_dec(void) {}

/*
 *  Searches for a binary operator a list of operators. The list is stored in
 *  the array "list". The last entry in the list should be set to 0.
 *
 *  The index of an operator in "list" (if found) is returned in "opidx". If
 *  no operator is found, nextop() returns 0.
 *
 *  If an operator is found in the expression, it cannot be used in a function
 *  call with omitted parantheses. Mark this...
 *
 *  Global references: sc_allowproccall   (modified)
 */
static int nextop(int *opidx,int *list)
{
  *opidx=0;
  while (*list){
    if (matchtoken(*list)){
      sc_allowproccall=FALSE;
      return TRUE;      /* found! */
    } else {
      list+=1;
      *opidx+=1;
    } /* if */
  } /* while */
  return FALSE;         /* entire list scanned, nothing found */
}

SC_FUNC int check_userop(void (*oper)(void),int tag1,int tag2,int numparam,
                         value *lval,int *resulttag)
{
static char *binoperstr[] = { "*", "/", "%", "+", "-", "", "", "",
                              "", "", "", "<=", ">=", "<", ">", "==", "!=" };
static int binoper_savepri[] = { FALSE, FALSE, FALSE, FALSE, FALSE, FALSE,
                                 FALSE, FALSE, FALSE, FALSE, FALSE,
                                 TRUE, TRUE, TRUE, TRUE, FALSE, FALSE };
static char *unoperstr[] = { "!", "-", "++", "--" };
static void (*unopers[])(void) = { lneg, neg, user_inc, user_dec };
  char opername[4] = "", symbolname[sNAMEMAX+1];
  int i,swapparams,savepri,savealt;
  int paramspassed;
  symbol *sym;

  /* since user-defined operators on untagged operands are forbidden, we have
   * a quick exit.
   */
  assert(numparam==1 || numparam==2);
  if (tag1==0 && (numparam==1 || tag2==0))
    return FALSE;

  savepri=savealt=FALSE;
  /* find the name with the operator */
  if (numparam==2) {
    if (oper==NULL) {
      /* assignment operator: a special case */
      strcpy(opername,"=");
      if (lval!=NULL && (lval->ident==iARRAYCELL || lval->ident==iARRAYCHAR))
        savealt=TRUE;
    } else {
      assert( (sizeof binoperstr / sizeof binoperstr[0]) == (sizeof op1 / sizeof op1[0]) );
      for (i=0; i<sizeof op1 / sizeof op1[0]; i++) {
        if (oper==op1[i]) {
          strcpy(opername,binoperstr[i]);
          savepri=binoper_savepri[i];
          break;
        } /* if */
      } /* for */
    } /* if */
  } else {
    assert(oper!=NULL);
    assert(numparam==1);
    /* try a select group of unary operators */
    assert( (sizeof unoperstr / sizeof unoperstr[0]) == (sizeof unopers / sizeof unopers[0]) );
    if (opername[0]=='\0') {
      for (i=0; i<sizeof unopers / sizeof unopers[0]; i++) {
        if (oper==unopers[i]) {
          strcpy(opername,unoperstr[i]);
          break;
        } /* if */
      } /* for */
    } /* if */
  } /* if */
  /* if not found, quit */
  if (opername[0]=='\0')
    return FALSE;

  /* create a symbol name from the tags and the operator name */
  assert(numparam==1 || numparam==2);
  operator_symname(symbolname,opername,tag1,tag2,numparam,tag2);
  swapparams=FALSE;
  sym=findglb(symbolname,sGLOBAL);
  if (sym==NULL /*|| (sym->usage & uDEFINE)==0*/) {  /* ??? should not check uDEFINE; first pass clears these bits */
    /* check for commutative operators */
    if (tag1==tag2 || oper==NULL || !commutative(oper))
      return FALSE;             /* not commutative, cannot swap operands */
    /* if arrived here, the operator is commutative and the tags are different,
     * swap tags and try again
     */
    assert(numparam==2);        /* commutative operator must be a binary operator */
    operator_symname(symbolname,opername,tag2,tag1,numparam,tag1);
    swapparams=TRUE;
    sym=findglb(symbolname,sGLOBAL);
    if (sym==NULL /*|| (sym->usage & uDEFINE)==0*/)
      return FALSE;
  } /* if */

  /* check existance and the proper declaration of this function */
  if ((sym->usage & uMISSING)!=0 || (sym->usage & uPROTOTYPED)==0) {
    char symname[2*sNAMEMAX+16];  /* allow space for user defined operators */
    funcdisplayname(symname,sym->name);
    if ((sym->usage & uMISSING)!=0)
      error(4,symname);           /* function not defined */
    if ((sym->usage & uPROTOTYPED)==0)
      error(71,symname);          /* operator must be declared before use */
  } /* if */

  /* we don't want to use the redefined operator in the function that
   * redefines the operator itself, otherwise the snippet below gives
   * an unexpected recursion:
   *    fixed:operator+(fixed:a, fixed:b)
   *        return a + b
   */
  if (sym==curfunc)
    return FALSE;

  /* for increment and decrement operators, the symbol must first be loaded
   * (and stored back afterwards)
   */
  if (oper==user_inc || oper==user_dec) {
    assert(!savepri);
    assert(lval!=NULL);
    if (lval->ident==iARRAYCELL || lval->ident==iARRAYCHAR)
      pushreg(sPRI);            /* save current address in PRI */
    rvalue(lval);               /* get the symbol's value in PRI */
  } /* if */

  assert(!savepri || !savealt); /* either one MAY be set, but not both */
  if (savepri) {
    /* the chained comparison operators require that the ALT register is
     * unmodified, so we save it here; actually, we save PRI because the normal
     * instruction sequence (without user operator) swaps PRI and ALT
     */
    pushreg(sPRI);              /* right-hand operand is in PRI */
  } else if (savealt) {
    /* for the assignment operator, ALT may contain an address at which the
     * result must be stored; this address must be preserved accross the
     * call
     */
    assert(lval!=NULL);         /* this was checked earlier */
    assert(lval->ident==iARRAYCELL || lval->ident==iARRAYCHAR); /* checked earlier */
    pushreg(sALT);
  } /* if */

  /* push parameters, call the function */
  paramspassed= (oper==NULL) ? 1 : numparam;
  switch (paramspassed) {
  case 1:
    pushreg(sPRI);
    break;
  case 2:
    /* note that 1) a function expects that the parameters are pushed
     * in reversed order, and 2) the left operand is in the secondary register
     * and the right operand is in the primary register */
    if (swapparams) {
      pushreg(sALT);
      pushreg(sPRI);
    } else {
      pushreg(sPRI);
      pushreg(sALT);
    } /* if */
    break;
  default:
    assert(0);
  } /* switch */
  markexpr(sPARM,NULL,0);       /* mark the end of a sub-expression */
  pushval((cell)paramspassed*sizeof(cell));
  assert(sym->ident==iFUNCTN);
  ffcall(sym,NULL,paramspassed);
  if (sc_status!=statSKIP)
    markusage(sym,uREAD);       /* do not mark as "used" when this call itself is skipped */
  if ((sym->usage & uNATIVE)!=0 && sym->x.lib!=NULL)
    sym->x.lib->value += 1;     /* increment "usage count" of the library */
  assert(resulttag!=NULL);
  *resulttag=sym->tag;          /* save tag of the called function */

  if (savepri || savealt)
    popreg(sALT);               /* restore the saved PRI/ALT that into ALT */
  if (oper==user_inc || oper==user_dec) {
    assert(lval!=NULL);
    if (lval->ident==iARRAYCELL || lval->ident==iARRAYCHAR)
      popreg(sALT);             /* restore address (in ALT) */
    store(lval);                /* store PRI in the symbol */
    moveto1();                  /* make sure PRI is restored on exit */
  } /* if */
  return TRUE;
}

SC_FUNC int matchtag(int formaltag,int actualtag,int allowcoerce)
{
  if (formaltag!=actualtag) {
    /* if the formal tag is zero and the actual tag is not "fixed", the actual
     * tag is "coerced" to zero
     */
    if (!allowcoerce || formaltag!=0 || (actualtag & FIXEDTAG)!=0)
      return FALSE;
  } /* if */
  return TRUE;
}

SC_FUNC int checktag(int tags[],int numtags,int exprtag)
{
  int i;

  assert(tags!=0);
  assert(numtags>0);
  for (i=0; i<numtags; i++)
    if (matchtag(tags[i],exprtag,TRUE))
      return TRUE;    /* matching tag */
  return FALSE;       /* no tag matched */
}

/*
 *  The AMX pseudo-processor has no direct support for logical (boolean)
 *  operations. These have to be done via comparing and jumping. Since we are
 *  already jumping through the code, we might as well implement an "early
 *  drop-out" evaluation (also called "short-circuit"). This conforms to
 *  standard C:
 *
 *  expr1 || expr2           expr2 will only be evaluated if expr1 is false.
 *  expr1 && expr2           expr2 will only be evaluated if expr1 is true.
 *
 *  expr1 || expr2 && expr3  expr2 will only be evaluated if expr1 is false
 *                           and expr3 will only be evaluated if expr1 is
 *                           false and expr2 is true.
 *
 *  Code generation for the last example proceeds thus:
 *
 *      evaluate expr1
 *      operator || found
 *      jump to "l1" if result of expr1 not equal to 0
 *      evaluate expr2
 *      ->  operator && found; skip to higher level in hierarchy diagram
 *          jump to "l2" if result of expr2 equal to 0
 *          evaluate expr3
 *          jump to "l2" if result of expr3 equal to 0
 *          set expression result to 1 (true)
 *          jump to "l3"
 *      l2: set expression result to 0 (false)
 *      l3:
 *      <-  drop back to previous hierarchy level
 *      jump to "l1" if result of expr2 && expr3 not equal to 0
 *      set expression result to 0 (false)
 *      jump to "l4"
 *  l1: set expression result to 1 (true)
 *  l4:
 *
 */

/*  Skim over terms adjoining || and && operators
 *  dropval   The value of the expression after "dropping out". An "or" drops
 *            out when the left hand is TRUE, so dropval must be 1 on "or"
 *            expressions.
 *  endval    The value of the expression when no expression drops out. In an
 *            "or" expression, this happens when both the left hand and the
 *            right hand are FALSE, so endval must be 0 for "or" expressions.
 */
static int skim(int *opstr,void (*testfunc)(int),int dropval,int endval,
                int (*hier)(value*),value *lval)
{
  int lvalue,hits,droplab,endlab,opidx;
  int allconst,foundop;
  cell constval;
  int index;
  cell cidx;

  stgget(&index,&cidx);         /* mark position in code generator */
  hits=FALSE;                   /* no logical operators "hit" yet */
  allconst=TRUE;                /* assume all values "const" */
  constval=0;
  droplab=0;                    /* to avoid a compiler warning */
  for ( ;; ) {
    lvalue=plnge1(hier,lval);   /* evaluate left expression */

    allconst= allconst && (lval->ident==iCONSTEXPR);
    if (allconst) {
      if (hits) {
        /* one operator was already found */
        if (testfunc==jmp_ne0)
          lval->constval= lval->constval || constval;
        else
          lval->constval= lval->constval && constval;
      } /* if */
      constval=lval->constval;  /* save result accumulated so far */
    } /* if */

    foundop=nextop(&opidx,opstr);
    if ((foundop || hits) && (lval->ident==iARRAY || lval->ident==iREFARRAY))
      error(33, lval->sym ? lval->sym->name : "-unknown-");  /* array was not indexed in an expression */
    if (foundop) {
      if (!hits) {
        /* this is the first operator in the list */
        hits=TRUE;
        droplab=getlabel();
      } /* if */
      dropout(lvalue,testfunc,droplab,lval);
    } else if (hits) {                       /* no (more) identical operators */
      dropout(lvalue,testfunc,droplab,lval); /* found at least one operator! */
      ldconst(endval,sPRI);
      jumplabel(endlab=getlabel());
      setlabel(droplab);
      ldconst(dropval,sPRI);
      setlabel(endlab);
      lval->sym=NULL;
      lval->tag=pc_addtag("bool");  /* force tag to be "bool" */
      lval->strict_type=stBOOL;
      if (allconst) {
        lval->ident=iCONSTEXPR;
        lval->constval=constval;
        stgdel(index,cidx);         /* scratch generated code and calculate */
      } else {
        lval->ident=iEXPRESSION;
        lval->constval=0;
      } /* if */
      return FALSE;
    } else {
      return lvalue;            /* none of the operators in "opstr" were found */
    } /* if */

  } /* while */
}

/*
 *  Reads into the primary register the variable pointed to by lval if
 *  plunging through the hierarchy levels detected an lvalue. Otherwise
 *  if a constant was detected, it is loaded. If there is no constant and
 *  no lvalue, the primary register must already contain the expression
 *  result.
 *
 *  After that, the compare routines "jmp_ne0" or "jmp_eq0" are called, which
 *  compare the primary register against 0, and jump to the "early drop-out"
 *  label "exit1" if the condition is true.
 */
static void dropout(int lvalue,void (*testfunc)(int val),int exit1,value *lval)
{
  if (lvalue)
    rvalue(lval);
  else if (lval->ident==iCONSTEXPR)
    ldconst(lval->constval,sPRI);
  (*testfunc)(exit1);
}

static void checkfunction(value *lval)
{
  symbol *sym=lval->sym;

  if (sym==NULL || (sym->ident!=iFUNCTN && sym->ident!=iREFFUNC))
    return;             /* no known symbol, or not a function result */

  if ((sym->usage & uDEFINE)!=0) {
    /* function is defined, can now check the return value (but make an
     * exception for directly recursive functions)
     */
    symbol *target = (sym->is_inline_func && sym->mangled_sym) ? sym->mangled_sym : sym;
    if (sym!=curfunc && target!=curfunc && (target->usage & uRETVALUE)==0 && (sym->flags & flagNAKED)==0) {
      char symname[2*sNAMEMAX+16];  /* allow space for user defined operators */
      funcdisplayname(symname,sym->name);
      error(209,symname);       /* function should return a value */
    } /* if */
  } else {
    /* function not yet defined, set */
    sym->usage|=uRETVALUE;      /* make sure that a future implementation of
                                 * the function uses "return <value>" */
  } /* if */
}

/*
 *  Plunge to a lower level
 */
static int plnge(int *opstr,int opoff,int (*hier)(value *lval),value *lval,
                 char *forcetag,int chkbitwise)
{
  int lvalue,opidx;
  int count;
  value lval2 = {0};

  lvalue=plnge1(hier,lval);
  if (nextop(&opidx,opstr)==0)
    return lvalue;              /* no operator in "opstr" found */
  if (lvalue) {
    if (pc_optimize>sOPTIMIZE_NONE && lval->ident==iVARIABLE &&
        lval->sym!=NULL && lval->sym->has_constval &&
        (lval->sym->usage & uCONST)!=0) {
      markusage(lval->sym,uREAD);
      lval->ident=iCONSTEXPR;
      lval->constval=lval->sym->constval_init;
      opt_stats.cfold_hits++;
    } else {
      rvalue(lval);
    }
  }
  count=0;
  do {
    if (chkbitwise && count++>0 && bitwise_opercount!=0)
      error(212);
    opidx+=opoff;               /* add offset to index returned by nextop() */
    if (op1[opidx]==ob_add && (lval->is_string || lval->ident==iARRAY || lval->ident==iREFARRAY)) {
      if (lval->is_string) {
        sc_need_slice_rt=TRUE;
        pushreg(sPRI);
        if (hier(&lval2))
          rvalue(&lval2);
        pushreg(sPRI);
        call_slice_rt(lval2.is_string ? "__str_concat" : "__str_append_cstr",2);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->is_string=TRUE;
        continue;
      } else {
        /* C-string literal + dynamic string */
        int stg_idx,stg_cidx;
        stgget(&stg_idx,&stg_cidx);
        pushreg(sPRI);
        if (hier(&lval2))
          rvalue(&lval2);
        if (lval2.is_string) {
          sc_need_slice_rt=TRUE;
          pushreg(sPRI);
          call_slice_rt("__str_cstr_concat",2);
          clear_value(lval);
          lval->ident=iEXPRESSION;
          lval->is_string=TRUE;
          continue;
        } else {
          stgdel(stg_idx,stg_cidx);
          error(33,"-unknown-");
          continue;
        } /* if */
      } /* if */
    } /* if */
    if ((op1[opidx]==ob_eq || op1[opidx]==ob_ne)
        && (lval->is_string || lval->ident==iARRAY || lval->ident==iREFARRAY))
    {
      int is_neq=(op1[opidx]==ob_ne);
      if (lval->is_string) {
        pushreg(sPRI);
        if (hier(&lval2))
          rvalue(&lval2);
        if (lval2.is_string || lval2.ident==iARRAY || lval2.ident==iREFARRAY) {
          sc_need_slice_rt=TRUE;
          pushreg(sPRI);
          call_slice_rt(lval2.is_string ? "__str_eq" : "__str_eq_cstr",2);
          if (is_neq)
            lneg();
          clear_value(lval);
          lval->ident=iEXPRESSION;
          lval->tag=pc_addtag("bool");
          continue;
        } else {
          popreg(sALT);
          if (is_neq) ob_ne(); else ob_eq();
          clear_value(lval);
          lval->ident=iEXPRESSION;
          lval->tag=pc_addtag("bool");
          continue;
        } /* if */
      } else {
        pushreg(sPRI);
        if (hier(&lval2))
          rvalue(&lval2);
        if (lval2.is_string) {
          sc_need_slice_rt=TRUE;
          popreg(sALT);
          pushreg(sPRI);
          pushreg(sALT);
          call_slice_rt("__str_eq_cstr",2);
          if (is_neq)
            lneg();
          clear_value(lval);
          lval->ident=iEXPRESSION;
          lval->tag=pc_addtag("bool");
          continue;
        } /* if */
        popreg(sALT);
        if (is_neq) ob_ne(); else ob_eq();
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->tag=pc_addtag("bool");
        continue;
      } /* if */
    } /* if */
    plnge2(op1[opidx],hier,lval,&lval2);
    lval->strict_type=stNONE;
    if (op1[opidx]==ob_and || op1[opidx]==ob_or)
      bitwise_opercount++;
    if (forcetag!=NULL)
      lval->tag=pc_addtag(forcetag);
  } while (nextop(&opidx,opstr)); /* do */
  return FALSE;         /* result of expression is not an lvalue */
}

/*  plnge_rel
 *
 *  Binary plunge to lower level; this is very simular to plnge, but
 *  it has special code generation sequences for chained operations.
 */
static int plnge_rel(int *opstr,int opoff,int (*hier)(value *lval),value *lval)
{
  int lvalue,opidx;
  value lval2={0};
  int count;

  /* this function should only be called for relational operators */
  assert(op1[opoff]==os_le);
  lvalue=plnge1(hier,lval);
  if (nextop(&opidx,opstr)==0)
    return lvalue;              /* no operator in "opstr" found */
  if (lvalue) {
    if (pc_optimize>sOPTIMIZE_NONE && lval->ident==iVARIABLE &&
        lval->sym!=NULL && lval->sym->has_constval &&
        (lval->sym->usage & uCONST)!=0) {
      markusage(lval->sym,uREAD);
      lval->ident=iCONSTEXPR;
      lval->constval=lval->sym->constval_init;
      opt_stats.cfold_hits++;
    } else {
      rvalue(lval);
    }
  }
  count=0;
  lval->boolresult=TRUE;
  do {
    /* same check as in plnge(), but "chkbitwise" is always TRUE */
    if (count>0 && bitwise_opercount!=0)
      error(212);
    if (count>0) {
      relop_prefix();
      lval2.boolresult=lval->boolresult;
      *lval=lval2;      /* copy right hand expression of the previous iteration */
    } /* if */
    opidx+=opoff;
    plnge2(op1[opidx],hier,lval,&lval2);
    if (count++>0)
      relop_suffix();
  } while (nextop(&opidx,opstr)); /* enddo */
  lval->constval=lval->boolresult;
  lval->tag=pc_addtag("bool");    /* force tag to be "bool" */
  lval->strict_type=stBOOL;
  return FALSE;         /* result of expression is not an lvalue */
}

/*  plnge1
 *
 *  Unary plunge to lower level
 *  Called by: skim(), plnge(), plnge2(), plnge_rel(), hier14() and hier13()
 */
static int plnge1(int (*hier)(value *lval),value *lval)
{
  int lvalue,index;
  cell cidx;

  stgget(&index,&cidx); /* mark position in code generator */
  lvalue=(*hier)(lval);
  if (lval->ident==iCONSTEXPR)
    stgdel(index,cidx); /* load constant later */
  return lvalue;
}

/*  plnge2
 *
 *  Binary plunge to lower level
 *  Called by: plnge(), plnge_rel(), hier14() and hier1()
 */
static void plnge2(void (*oper)(void),
                   int (*hier)(value *lval),
                   value *lval1,value *lval2)
{
  int index,alt_idx=-1;
  cell cidx,alt_cidx=0;

  stgget(&index,&cidx);             /* mark position in code generator */
  if (lval1->ident==iCONSTEXPR) {   /* constant on left side; it is not yet loaded */
    if (plnge1(hier,lval2)) {
      if (pc_optimize>sOPTIMIZE_NONE && lval2->ident==iVARIABLE &&
          lval2->sym!=NULL && lval2->sym->has_constval &&
          (lval2->sym->usage & uCONST)!=0) {
        markusage(lval2->sym,uREAD);
        lval2->ident=iCONSTEXPR;
        lval2->constval=lval2->sym->constval_init;
        opt_stats.cfold_hits++;
        ldconst(lval2->constval<<dbltest(oper,lval2,lval1),sPRI);
      } else {
        rvalue(lval2);                /* load lvalue now */
      }
    } else if (lval2->ident==iCONSTEXPR)
      ldconst(lval2->constval<<dbltest(oper,lval2,lval1),sPRI);
    stgget(&alt_idx,&alt_cidx);
    ldconst(lval1->constval<<dbltest(oper,lval2,lval1),sALT);
                   /* ^ doubling of constants operating on integer addresses */
                   /*   is restricted to "add" and "subtract" operators */
  } else {                          /* non-constant on left side */
    pushreg(sPRI);
    if (plnge1(hier,lval2)) {
      if (pc_optimize>sOPTIMIZE_NONE && lval2->ident==iVARIABLE &&
          lval2->sym!=NULL && lval2->sym->has_constval &&
          (lval2->sym->usage & uCONST)!=0) {
        markusage(lval2->sym,uREAD);
        lval2->ident=iCONSTEXPR;
        lval2->constval=lval2->sym->constval_init;
        opt_stats.cfold_hits++;
      } else {
        rvalue(lval2);
      }
    }
    if (lval2->ident==iCONSTEXPR) { /* constant on right side */
      if (commutative(oper)) {      /* test for commutative operators */
        value lvaltmp = {0};
        stgdel(index,cidx);         /* scratch pushreg() and constant fetch (then
                                     * fetch the constant again */
        stgget(&alt_idx,&alt_cidx);
        ldconst(lval2->constval<<dbltest(oper,lval1,lval2),sALT);
        /* now, the primary register has the left operand and the secondary
         * register the right operand; swap the "lval" variables so that lval1
         * is associated with the secondary register and lval2 with the
         * primary register, as is the "normal" case.
         */
        lvaltmp=*lval1;
        *lval1=*lval2;
        *lval2=lvaltmp;
      } else {
        ldconst(lval2->constval<<dbltest(oper,lval1,lval2),sPRI);
        popreg(sALT);   /* pop result of left operand into secondary register */
      } /* if */
    } else {            /* non-constants on both sides */
      popreg(sALT);
      if (dbltest(oper,lval1,lval2))
        cell2addr();                    /* double primary register */
      if (dbltest(oper,lval2,lval1))
        cell2addr_alt();                /* double secondary register */
    } /* if */
  } /* if */
  if (oper) {
    /* If used in an expression, a function should return a value.
     * If the function has been defined, we can check this. If the
     * function was not defined, we can set this requirement (so that
     * a future function definition can check this bit.
     */
    checkfunction(lval1);
    checkfunction(lval2);
    /* Also, if a function result is used in an expression, assume that it
     * has no side effects. This may not be accurate, but it does allow
     * the compiler to check the effect of the entire expression.
     */
    if ((lval1->sym!=NULL && (lval1->sym->ident==iFUNCTN || lval1->sym->ident==iREFFUNC))
        || (lval2->sym!=NULL && (lval2->sym->ident==iFUNCTN || lval2->sym->ident==iREFFUNC)))
      pc_sideeffect=FALSE;
    if (lval1->ident==iARRAY || lval1->ident==iREFARRAY) {
      char *ptr=(lval1->sym!=NULL) ? lval1->sym->name : "-unknown-";
      error(33,ptr);                    /* array must be indexed */
    } else if (lval2->ident==iARRAY || lval2->ident==iREFARRAY) {
      char *ptr=(lval2->sym!=NULL) ? lval2->sym->name : "-unknown-";
      error(33,ptr);                    /* array must be indexed */
    } /* if */
    /* ??? ^^^ should do same kind of error checking with functions */

    /* check whether an "operator" function is defined for the tag names
     * (a constant expression cannot be optimized in that case)
     */
    if (check_userop(oper,lval1->tag,lval2->tag,2,NULL,&lval1->tag)) {
      lval1->ident=iEXPRESSION;
      lval1->constval=0;
    } else if (lval1->ident==iCONSTEXPR && lval2->ident==iCONSTEXPR) {
      /* only constant expression if both constant */
      stgdel(index,cidx);       /* scratch generated code and calculate */
      check_tagmismatch(lval1->tag,lval2->tag,FALSE,-1);
      lval1->constval=calc(lval1->constval,oper,lval2->constval,&lval1->boolresult);
    } else {
      int folded=FALSE;
      check_tagmismatch(lval1->tag,lval2->tag,FALSE,-1);
      if (pc_optimize>sOPTIMIZE_NONE &&
          dbltest(oper,lval1,lval2)==0 && dbltest(oper,lval2,lval1)==0) {
        if (lval1->ident==iCONSTEXPR && alt_idx>=0) {
          /* Constant in sALT (left-const or swapped commutative right-const), non-const in sPRI */
          cell c=lval1->constval;
          if ((oper==ob_add && c==0) ||
              (oper==os_mult && c==1) ||
              (oper==ob_or && c==0) ||
              (oper==ob_xor && c==0) ||
              (oper==ob_and && c==(cell)~0)) {
            stgdel(alt_idx,alt_cidx);
            folded=TRUE;
          } else if ((oper==os_mult && c==0) || (oper==ob_and && c==0)) {
            stgdel(alt_idx,alt_cidx);
            ldconst(0,sPRI);
            folded=TRUE;
          } else if (oper==os_mult && c==-1) {
            stgdel(alt_idx,alt_cidx);
            neg();
            folded=TRUE;
          } else if (oper==os_mult && c>1 && ((ucell)c & ((ucell)c - 1))==0) {
            int sh=0;
            ucell u=(ucell)c;
            while (u>1) { u>>=1; sh++; }
            if (sh>=1 && sh<PAWN_CELL_SIZE-1) {
              stgdel(alt_idx,alt_cidx);
              stgwrite("\tshl.c.pri ");
              outval(sh,TRUE);
              code_idx+=opcodes(1)+opargs(1);
              folded=TRUE;
            }
          }
        } else if (lval2->ident==iCONSTEXPR) {
          /* Non-commutative right-const: left operand was in sPRI before index/cidx */
          cell c=lval2->constval;
          if ((oper==ob_sub && c==0) ||
              (oper==os_div && c==1) ||
              ((oper==ob_sal || oper==os_sar || oper==ou_sar) && c==0)) {
            stgdel(index,cidx);
            folded=TRUE;
          } else if (oper==os_div && c==-1) {
            stgdel(index,cidx);
            neg();
            folded=TRUE;
          } else if (oper==ob_sal && c>0 && c<PAWN_CELL_SIZE) {
            stgdel(index,cidx);
            stgwrite("\tshl.c.pri ");
            outval(c,TRUE);
            code_idx+=opcodes(1)+opargs(1);
            folded=TRUE;
          } else if (oper==ou_sar && c>0 && c<PAWN_CELL_SIZE) {
            stgdel(index,cidx);
            stgwrite("\tshr.c.pri ");
            outval(c,TRUE);
            code_idx+=opcodes(1)+opargs(1);
            folded=TRUE;
          }
        }
      }
      if (folded)
        opt_stats.cfold_hits++;
      else
        (*oper)();                /* do the (signed) operation */
      lval1->ident=iEXPRESSION;
    } /* if */
  } /* if */
}

static cell flooreddiv(cell a,cell b,int return_remainder)
{
  cell q,r;

  if (b==0) {
    error(29);
    return 0;
  } /* if */
  /* first implement truncated division in a portable way */
  #define IABS(a)       ((a)>=0 ? (a) : (-a))
  q=IABS(a)/IABS(b);
  if ((cell)(a ^ b)<0)
    q=-q;               /* swap sign if either "a" or "b" is negative (but not both) */
  r=a-q*b;              /* calculate the matching remainder */
  /* now "fiddle" with the values to get floored division */
  if (r!=0 && (cell)(r ^ b)<0) {
    q--;
    r+=b;
  } /* if */
  return return_remainder ? r : q;
}

static cell calc(cell left,void (*oper)(),cell right,char *boolresult)
{
  if (oper==ob_or)
    return (left | right);
  else if (oper==ob_xor)
    return (left ^ right);
  else if (oper==ob_and)
    return (left & right);
  else if (oper==ob_eq)
    return (left == right);
  else if (oper==ob_ne)
    return (left != right);
  else if (oper==os_le)
    return *boolresult &= (char)(left <= right), right;
  else if (oper==os_ge)
    return *boolresult &= (char)(left >= right), right;
  else if (oper==os_lt)
    return *boolresult &= (char)(left < right), right;
  else if (oper==os_gt)
    return *boolresult &= (char)(left > right), right;
  else if (oper==os_sar)
    return (left >> (int)right);
  else if (oper==ou_sar)
    return ((ucell)left >> (ucell)right);
  else if (oper==ob_sal)
    return ((ucell)left << (int)right);
  else if (oper==ob_add)
    return (left + right);
  else if (oper==ob_sub)
    return (left - right);
  else if (oper==os_mult)
    return (left * right);
  else if (oper==os_div)
    return flooreddiv(left,right,0);
  else if (oper==os_mod)
    return flooreddiv(left,right,1);
  else
    error(29);  /* invalid expression, assumed 0 (this should never occur) */
  return 0;
}

SC_FUNC int expression(cell *val,int *tag,symbol **symptr,int chkfuncresult)
{
  int locheap=decl_heap;
  value lval={0};

  if (hier14(&lval))
    rvalue(&lval);
  /* scrap any arrays left on the heap */
  assert(decl_heap>=locheap);
  modheap((locheap-decl_heap)*sizeof(cell));  /* remove heap space, so negative delta */
  decl_heap=locheap;

  if (lval.ident==iCONSTEXPR && val!=NULL)    /* constant expression */
    *val=lval.constval;
  if (tag!=NULL)
    *tag=lval.tag;
  if (symptr!=NULL)
    *symptr=lval.sym;
  if (chkfuncresult)
    checkfunction(&lval);
  sc_last_expr_ident=lval.ident;
  sc_last_expr_constval=(lval.ident==iCONSTEXPR) ? lval.constval : 0;
  sc_last_expr_is_string=lval.is_string;
  sc_last_expr_is_slice=lval.is_slice;
  sc_last_expr_strict_type=lval.strict_type;
  sc_last_expr_is_json_elem=lval.is_json_elem;
  sc_last_expr_is_file_read=lval.is_file_read;
  sc_last_expr_class_id=lval.class_id;
  sc_last_expr_exact_class_id=lval.exact_class_id;
  sc_last_expr_own_expr=lval.own_expr;
  sc_last_expr_own_sym=lval.own_sym;
  return lval.ident;
}

SC_FUNC int sc_getstateid(constvalue **automaton,constvalue **state)
{
  char name[sNAMEMAX+1];
  cell val;
  char *str;
  int fsa,islabel;

  assert(automaton!=NULL);
  assert(state!=NULL);
  if (!(islabel=matchtoken(tLABEL)) && !needtoken(tSYMBOL))
    return 0;

  tokeninfo(&val,&str);
  assert(strlen(str)<sizeof name);
  strcpy(name,str);
  if (islabel || matchtoken(':')) {
    /* token is an automaton name, add the name and get a new token */
    *automaton=automaton_find(name);
    /* read in the state name before checking the automaton, to keep the parser
     * going (an "unknown automaton" error may occur when the "state" instruction
     * precedes any state definition)
     */
    if (!needtoken(tSYMBOL))
      return 0;
    tokeninfo(&val,&str);        /* do not copy the name yet, must check automaton first */
    if (*automaton==NULL) {
      error_suggest(86,name,NULL,estAUTOMATON,0);   /* unknown automaton */
      return 0;
    } /* if */
    assert((*automaton)->index>0);
    assert(strlen(str)<sizeof name);
    strcpy(name,str);
  } else {
    *automaton=automaton_find("");
    assert(*automaton!=NULL);
    assert((*automaton)->index==0);
  } /* if */
  assert(*automaton!=NULL);
  fsa=(*automaton)->index;

  assert(*automaton!=NULL);
  *state=state_find(name,fsa);
  if (*state==NULL) {
    char *fsaname=(*automaton)->name;
    if (*fsaname=='\0')
      fsaname="<main>";
    error_suggest(87,name,fsaname,estSTATE,fsa);    /* unknown state for automaton */
    return 0;
  } /* if */

  return 1;
}

SC_FUNC cell array_totalsize(symbol *sym)
{
  cell length;

  assert(sym!=NULL);
  assert(sym->ident==iARRAY || sym->ident==iREFARRAY);
  length=sym->dim.array.length;
  if (sym->dim.array.level > 0) {
    cell sublength=array_totalsize(finddepend(sym));
    if (sublength>0)
      length=length+length*sublength;
    else
      length=0;
  } /* if */
  return length;
}

static cell array_levelsize(symbol *sym,int level)
{
  assert(sym!=NULL);
  assert(sym->ident==iARRAY || sym->ident==iREFARRAY);
  assert(level <= sym->dim.array.level);
  while (level-- > 0) {
    sym=finddepend(sym);
    assert(sym!=NULL);
  } /* if */
  return sym->dim.array.length;
}

/*  hier14
 *
 *  Lowest hierarchy level (except for the , operator).
 *
 *  Global references: sc_intest        (reffered to only)
 *                     sc_allowproccall (modified)
 */
static int hier14(value *lval1)
{
  int lvalue;
  value lval2={0},lval3={0};
  void (*oper)(void);
  int tok,level,i;
  cell val;
  char *st;
  int bwcount,leftarray;
  cell arrayidx1[sDIMEN_MAX],arrayidx2[sDIMEN_MAX];  /* last used array indices */
  cell *org_arrayidx;

  bwcount=bitwise_opercount;
  bitwise_opercount=0;
  /* initialize the index arrays with unlikely constant indices; note that
   * these indices will only be changed when the array is indexed with a
   * constant, and that negative array indices are invalid (so actually, any
   * negative value would do).
   */
  for (i=0; i<sDIMEN_MAX; i++)
    arrayidx1[i]=arrayidx2[i]=(cell)CELL_MAX;
  org_arrayidx=lval1->arrayidx; /* save current pointer, to reset later */
  if (lval1->arrayidx==NULL)
    lval1->arrayidx=arrayidx1;
  lvalue=plnge1(hier13,lval1);
  if (lval1->ident!=iARRAYCELL && lval1->ident!=iARRAYCHAR)
    lval1->arrayidx=NULL;
  if (lval1->ident==iCONSTEXPR) /* load constant here */
    ldconst(lval1->constval,sPRI);
  tok=lex(&val,&st);
  switch (tok) {
    case taOR:
      oper=ob_or;
      break;
    case taXOR:
      oper=ob_xor;
      break;
    case taAND:
      oper=ob_and;
      break;
    case taADD:
      oper=ob_add;
      break;
    case taSUB:
      oper=ob_sub;
      break;
    case taMULT:
      oper=os_mult;
      break;
    case taDIV:
      oper=os_div;
      break;
    case taMOD:
      oper=os_mod;
      break;
    case taSHRU:
      oper=ou_sar;
      break;
    case taSHR:
      oper=os_sar;
      break;
    case taSHL:
      oper=ob_sal;
      break;
    case '=':           /* simple assignment */
      oper=NULL;
      if (sc_intest)
        error(211);     /* possibly unintended assignment */
      break;
    default:
      lexpush();
      bitwise_opercount=bwcount;
      lval1->arrayidx=org_arrayidx; /* restore array index pointer */
      return lvalue;
  } /* switch */

  /* if we get here, it was an assignment; first check a few special cases
   * and then the general */
  if (lval1->sym!=NULL)
    lval1->sym->exact_class_id=0;
  if (lval1->ident==iARRAYCHAR) {
    /* special case, assignment to packed character in a cell is permitted */
    lvalue=TRUE;
  } else if (lval1->ident==iARRAY || lval1->ident==iREFARRAY) {
    /* array assignment is permitted too (with restrictions) */
    if (oper)
      return error(23); /* array assignment must be simple assigment */
    assert(lval1->sym!=NULL);
    if (array_totalsize(lval1->sym)==0)
      return error(46,lval1->sym->name);        /* unknown array size */
    lvalue=TRUE;
  } /* if */

  /* operand on left side of assignment must be lvalue */
  if (!lvalue)
    return error(22);                   /* must be lvalue */
  /* may not change "constant" parameters */
  if (lval1->sym!=NULL && (lval1->sym->usage & uCONST)!=0)
    return error(22);           /* assignment to const argument */
  sc_allowproccall=FALSE;       /* may no longer use "procedure call" syntax */

  lval3=*lval1;         /* save symbol to enable storage of expresion result */
  lval1->arrayidx=org_arrayidx; /* restore array index pointer */
  if (lval1->is_string && (oper==NULL || oper==ob_add)) {
    int save_addr = (lval1->ident==iARRAYCELL || lval1->ident==iARRAYCHAR);
    sc_need_slice_rt=TRUE;
    if (save_addr && lval1->sym!=NULL && lval1->sym->own_mode!=owNONE)
      own_check_mutate(lval1->sym);
    if (save_addr)
      pushreg(sPRI);
    if (oper==ob_add) {
      rvalue(lval1);
      pushreg(sPRI);
      if (hier14(&lval2))
        rvalue(&lval2);
      check_strict_type(stSTRING,lval2.strict_type,lval2.tag,lval2.ident,lval2.is_string);
      pushreg(sPRI);
      call_slice_rt(lval2.is_string ? "__str_concat" : "__str_append_cstr",2);
    } else {
      if (hier14(&lval2))
        rvalue(&lval2);
      if (lval2.is_json_elem) {
        emit_json_unbox_sc3(stSTRING);
      } else {
        check_strict_type(stSTRING,lval2.strict_type,lval2.tag,lval2.ident,lval2.is_string);
        if (!lval2.is_string && (lval2.ident==iARRAY || lval2.ident==iREFARRAY)) {
          pushreg(sPRI);
          call_slice_rt("__str_from_cstr",1);
        } /* if */
      }
    } /* if */
    if (save_addr)
      popreg(sALT);
    store(&lval3);
    if (lval3.ident==iVARIABLE && lval3.sym!=NULL &&
        (lval3.sym->own_mode!=owNONE || lval2.own_expr!=oexNONE ||
         (lval2.own_sym!=NULL && lval2.own_sym->own_mode!=owNONE))) {
      sc_last_expr_is_slice=lval2.is_slice;
      own_check_store(lval3.sym,lval2.own_expr,lval2.own_sym);
    }
    clear_value(lval1);
    lval1->ident=iEXPRESSION;
    lval1->is_string=TRUE;
    lval1->strict_type=stSTRING;
    if (lval3.sym!=NULL)
      markusage(lval3.sym,uWRITTEN);
    pc_sideeffect=TRUE;
    bitwise_opercount=bwcount;
    return FALSE;
  } /* if */
  if (lval1->ident==iARRAYCELL || lval1->ident==iARRAYCHAR
      || lval1->ident==iARRAY || lval1->ident==iREFARRAY)
  {
    /* if indirect fetch: save PRI (cell address) */
    if (oper) {
      pushreg(sPRI);
      rvalue(lval1);
    } /* if */
    lval2.arrayidx=arrayidx2;
    plnge2(oper,hier14,lval1,&lval2);
    if (lval2.ident!=iARRAYCELL && lval2.ident!=iARRAYCHAR)
      lval2.arrayidx=NULL;
    if (oper)
      popreg(sALT);
    if (!oper && lval3.arrayidx!=NULL && lval2.arrayidx!=NULL
        && lval3.ident==lval2.ident && lval3.sym==lval2.sym)
    {
      int same=TRUE;
      assert(lval2.arrayidx==arrayidx2);
      for (i=0; i<sDIMEN_MAX; i++) {
        same=same && (lval3.arrayidx[i]==lval2.arrayidx[i]);
      } /* for */
      if (same)
        error(226,lval3.sym->name);   /* self-assignment */
    } /* if */
  } else {
    if (oper) {
      rvalue(lval1);
      plnge2(oper,hier14,lval1,&lval2);
    } else {
      /* if direct fetch and simple assignment: no "push"
       * and "pop" needed -> call hier14() directly, */
      if (hier14(&lval2))
        rvalue(&lval2);               /* instead of plnge2(). */
      else if (lval2.ident==iVARIABLE)
        lval2.ident=iEXPRESSION;      /* mark as "rvalue" if it is not an "lvalue" */
      checkfunction(&lval2);
      /* check whether lval2 and lval3 (old lval1) refer to the same variable */
      if (lval2.ident==iVARIABLE && lval3.ident==lval2.ident && lval3.sym==lval2.sym) {
        assert(lval3.sym!=NULL);
        error(226,lval3.sym->name);   /* self-assignment */
      } /* if */
    } /* if */
  } /* if */
  /* Array elements are sometimes considered as sub-arrays --when the
   * array index is an enumeration field and the enumeration size is greater
   * than 1. If the expression on the right side of the assignment is a cell,
   * or if an operation is in effect, this does not apply.
   */
  leftarray= lval3.ident==iARRAY || lval3.ident==iREFARRAY
             || ((lval3.ident==iARRAYCELL || lval3.ident==iARRAYCHAR)
                 && lval3.constval>1 && lval3.sym->dim.array.level==0
                 && !oper && (lval2.ident==iARRAY || lval2.ident==iREFARRAY));
  if (leftarray) {
    /* Left operand is an array, right operand should be an array variable
     * of the same size and the same dimension, an array literal (of the
     * same size) or a literal string. For single-dimensional arrays without
     * tag for the index, it is permitted to assign a smaller array into a
     * larger one (without warning). This is to make it easier to work with
     * strings.
     */
    int exactmatch=TRUE;
    int idxtag=0;
    int ltlength=(int)lval3.sym->dim.array.length;
    if ((lval3.ident==iARRAYCELL || lval3.ident==iARRAYCHAR)
        && lval3.constval>0 && lval3.sym->dim.array.level==0)
    {
      ltlength=(int)lval3.constval;
    } /* if */
    if (lval2.ident!=iARRAY && lval2.ident!=iREFARRAY
        && (lval2.sym==NULL || lval2.constval<=0))
      error(33,lval3.sym->name);        /* array must be indexed */
    if (lval2.sym!=NULL) {
      if (lval2.constval==0) {
        val=lval2.sym->dim.array.length;/* array variable */
      } else {
        val=lval2.constval;
        if (lval2.sym->dim.array.level!=0)
          error(28,lval2.sym->name);
      } /* if */
      level=lval2.sym->dim.array.level;
      idxtag=lval2.sym->x.tags.index;
      if (level==0 && idxtag==0 && lval3.sym->x.tags.index==0)
        exactmatch=FALSE;
    } else {
      val=lval2.constval;               /* literal array */
      level=0;
      /* If val is negative, it means that lval2 is a literal string.
       * The string array size may be smaller than the destination
       * array, provided that the destination array does not have an
       * index tag.
       */
      if (val<0) {
        val=-val;
        if (lval3.sym->x.tags.index==0)
          exactmatch=FALSE;
      } /* if */
    } /* if */
    if (lval3.sym->dim.array.level!=level)
      return error(48); /* array dimensions must match */
    else if (ltlength<val || (exactmatch && ltlength>val) || val==0)
      return error(47); /* array sizes must match */
    else if (lval3.ident!=iARRAYCELL)
      check_index_tagmismatch((lval2.sym!=NULL) ? lval2.sym->name : lval3.sym->name,lval3.sym->x.tags.index,idxtag,TRUE,0);
    if (level>0) {
      /* check the sizes of all sublevels too */
      symbol *sym1 = lval3.sym;
      symbol *sym2 = lval2.sym;
      int i;
      assert(sym1!=NULL && sym2!=NULL);
      /* ^^^ sym2 must be valid, because only variables can be
       *     multi-dimensional (there are no multi-dimensional literals),
       *     sym1 must be valid because it must be an lvalue
       */
      assert(exactmatch);
      for (i=0; i<level; i++) {
        sym1=finddepend(sym1);
        sym2=finddepend(sym2);
        assert(sym1!=NULL && sym2!=NULL);
        /* ^^^ both arrays have the same dimensions (this was checked
         *     earlier) so the dependend should always be found
         */
        if (sym1->dim.array.length!=sym2->dim.array.length)
          error(47);    /* array sizes must match */
        else
          check_index_tagmismatch(sym2->name,sym1->x.tags.index,sym2->x.tags.index,TRUE,0);
      } /* for */
      /* get the total size in cells of the multi-dimensional array */
      val=array_totalsize(lval3.sym);
      assert(val>0);    /* already checked */
    } /* if */
  } else {
    /* left operand is not an array, right operand should then not be either */
    if (lval3.strict_type==stANY && !oper && !lval2.is_string
        && (lval2.ident==iARRAY || lval2.ident==iREFARRAY))
    {
      sc_need_slice_rt=TRUE;
      pushreg(sPRI);
      call_slice_rt("__str_from_cstr",1);
    } else if (lval3.strict_type>=stINT) {
      if (lval2.is_file_read && lval3.strict_type==stJSON) {
        sc_need_slice_rt=TRUE;
        sc_need_json_rt=TRUE;
        pushreg(sPRI);
        call_slice_rt("__file_parse_auto",1);
        lval2.strict_type=stJSON;
        lval2.is_string=FALSE;
        lval2.own_expr=oexFRESH;
        lval2.own_sym=NULL;
      } else if (lval2.is_json_elem && lval3.strict_type<=stSTRING) {
        emit_json_unbox_sc3(lval3.strict_type);
      } else {
        check_strict_type_ex(lval3.strict_type,lval3.class_id,lval2.strict_type,lval2.class_id,lval2.tag,lval2.ident,lval2.is_string);
      }
    } else if (lval2.ident==iARRAY || lval2.ident==iREFARRAY) {
      error(6);         /* must be assigned to an array */
    } /* if */
  } /* if */
  if (leftarray) {
    memcopy(val*sizeof(cell));
  } else {
    if (lval3.ident==iARRAYCELL && lval3.sym!=NULL && lval3.sym->own_mode!=owNONE)
      own_check_mutate(lval3.sym);
    if (lval3.ident==iVARIABLE && lval3.sym!=NULL &&
        (lval3.sym->own_mode!=owNONE || lval2.own_expr!=oexNONE ||
         (lval2.own_sym!=NULL && lval2.own_sym->own_mode!=owNONE))) {
      sc_last_expr_is_slice=lval2.is_slice;
      own_check_store(lval3.sym,lval2.own_expr,lval2.own_sym);
    }
    if (lval3.strict_type==stNONE)
      check_userop(NULL,lval2.tag,lval3.tag,2,&lval3,&lval2.tag);
    store(&lval3);      /* now, store the expression result */
  } /* if */
  if (!oper && lval3.strict_type==stNONE)
    check_tagmismatch(lval3.tag,lval2.tag,TRUE,-1); /* tagname mismatch (if "oper", warning already given in plunge2()) */
  if (lval3.sym)
    markusage(lval3.sym,uWRITTEN);
  pc_sideeffect=TRUE;
  bitwise_opercount=bwcount;
  lval1->ident=iEXPRESSION;
  return FALSE;         /* expression result is never an lvalue */
}

static int hier13(value *lval)
{
  int lvalue=plnge1(hier12,lval);
  if (matchtoken('?')) {
    int locheap=decl_heap;      /* save current heap delta */
    long heap1,heap2;           /* max. heap delta either branch */
    int flab1=getlabel();
    int flab2=getlabel();
    value lval2={0};
    int array1,array2;

    if (lvalue) {
      rvalue(lval);
    } else if (lval->ident==iCONSTEXPR) {
      ldconst(lval->constval,sPRI);
      error(lval->constval ? 206 : 205);        /* redundant test */
    } else {
      checkfunction(lval);      /* if the test is a function, that function
                                 * should return a value */
    } /* if */
    if (sc_status!=statFIRST) {
      #if !defined NDEBUG
        int result=
      #endif
      popfront_heaplist(&heap1,&heap2);
      assert(result);           /* pop off equally many items than were pushed */
    } /* if */
    jmp_eq0(flab1);             /* go to second expression if primary register==0 */
    PUSHSTK_I(sc_allowtags);
    sc_allowtags=FALSE;         /* do not allow tagnames here (colon is a special token) */
    if (sc_status==statWRITE) {
      modheap(heap1*sizeof(cell));
      decl_heap+=heap1;         /* equilibrate the heap (see comment below) */
    } /* if */
    if (hier13(lval))
      rvalue(lval);
    if (lval->ident==iCONSTEXPR)        /* load constant here */
      ldconst(lval->constval,sPRI);
    sc_allowtags=(short)POPSTK_I();     /* restore */
    heap1=decl_heap-locheap;    /* save heap space used in "true" branch */
    assert(heap1>=0);
    decl_heap=locheap;          /* restore heap delta */
    jumplabel(flab2);
    setlabel(flab1);
    needtoken(':');
    if (sc_status==statWRITE) {
      modheap(heap2*sizeof(cell));
      decl_heap+=heap2;         /* equilibrate the heap (see comment below) */
    } /* if */
    if (hier13(&lval2))
      rvalue(&lval2);
    if (lval2.ident==iCONSTEXPR)        /* load constant here */
      ldconst(lval2.constval,sPRI);
    heap2=decl_heap-locheap;    /* save heap space used in "false" branch */
    assert(heap2>=0);
    array1= (lval->ident==iARRAY || lval->ident==iREFARRAY);
    array2= (lval2.ident==iARRAY || lval2.ident==iREFARRAY);
    if (array1 && !array2) {
      char *ptr=(lval->sym!=NULL) ? lval->sym->name : "-unknown-";
      error(33,ptr);            /* array must be indexed */
    } else if (!array1 && array2) {
      char *ptr=(lval2.sym!=NULL) ? lval2.sym->name : "-unknown-";
      error(33,ptr);            /* array must be indexed */
    } /* if */
    /* ??? if both are arrays, should check dimensions */
    check_tagmismatch(lval->tag,lval2.tag,FALSE,-1); /* tagname mismatch ('true' and 'false' expressions) */
    setlabel(flab2);
    if (sc_status==statFIRST) {
      /* Calculate the max. heap space used by either branch and save values of
       * max - heap1 and max - heap2. On the second pass, we use these values
       * to equilibrate the heap space used by either branch. This is needed
       * because we don't know (at compile time) which branch will be taken,
       * but the heap cannot be restored inside each branch because the result
       * on the heap may needed by the remaining expression.
       */
      int max=(heap1>heap2) ? heap1 : heap2;
      push_heaplist(max-heap1,max-heap2);
    } /* if */
    assert(sc_status!=statWRITE || heap1==heap2);
    if (lval->ident==iARRAY)
      lval->ident=iREFARRAY;    /* iARRAY becomes iREFARRAY */
    else if (lval->ident!=iREFARRAY)
      lval->ident=iEXPRESSION;  /* iREFARRAY stays iREFARRAY, rest becomes iEXPRESSION */
    pc_sideeffect=FALSE;        /* assume any of the sub-expressions had no side effect,
                                 * so that a warning is given if the result of the
                                 * expression is unused */
    return FALSE;               /* conditional expression is no lvalue */
  } else {
    return lvalue;
  } /* if */
}

/* the order of the operators in these lists is important and must be
 * the same as the order of the operators in the array "op1"
 */
static int list3[]  = {'*','/','%',0};
static int list4[]  = {'+','-',0};
static int list5[]  = {tSHL,tSHR,tSHRU,0};
static int list6[]  = {'&',0};
static int list7[]  = {'^',0};
static int list8[]  = {'|',0};
static int list9[]  = {tlLE,tlGE,'<','>',0};
static int list10[] = {tlEQ,tlNE,0};
static int list11[] = {tlAND,0};
static int list12[] = {tlOR,0};

static int hier12(value *lval)
{
  return skim(list12,jmp_ne0,1,0,hier11,lval);
}

static int hier11(value *lval)
{
  return skim(list11,jmp_eq0,0,1,hier10,lval);
}

static int hier10(value *lval)
{ /* ==, != */
  return plnge(list10,15,hier9,lval,"bool",TRUE);
}                  /* ^ this variable is the starting index in the op1[]
                    *   array of the operators of this hierarchy level */

static int hier9(value *lval)
{ /* <=, >=, <, > */
  return plnge_rel(list9,11,hier8,lval);
}

static int hier8(value *lval)
{ /* | */
  return plnge(list8,10,hier7,lval,NULL,FALSE);
}

static int hier7(value *lval)
{ /* ^ */
  return plnge(list7,9,hier6,lval,NULL,FALSE);
}

static int hier6(value *lval)
{ /* & */
  return plnge(list6,8,hier5,lval,NULL,FALSE);
}

static int hier5(value *lval)
{ /* <<, >>, >>> */
  return plnge(list5,5,hier4,lval,NULL,FALSE);
}

static int hier4(value *lval)
{ /* +, - */
  return plnge(list4,3,hier3,lval,NULL,FALSE);
}

static int hier3(value *lval)
{ /* *, /, % */
  return plnge(list3,0,hier2,lval,NULL,FALSE);
}

static int hier2(value *lval)
{
  int lvalue,tok;
  int tag,paranthese;
  cell val;
  char *st;
  symbol *sym;
  int saveresult;

  sym=NULL;
  tok=lex(&val,&st);
  switch (tok) {
  case tINC:                    /* ++lval */
    if (!hier2(lval))
      return error(22);         /* must be lvalue */
    assert(lval->sym!=NULL);
    if ((lval->sym->usage & uCONST)!=0)
      return error(22);         /* assignment to const argument */
    if (!check_userop(user_inc,lval->tag,0,1,lval,&lval->tag))
      inc(lval);                /* increase variable first */
    rvalue(lval);               /* and read the result into PRI */
    pc_sideeffect=TRUE;
    return FALSE;               /* result is no longer lvalue */
  case tDEC:                    /* --lval */
    if (!hier2(lval))
      return error(22);         /* must be lvalue */
    assert(lval->sym!=NULL);
    if ((lval->sym->usage & uCONST)!=0)
      return error(22);         /* assignment to const argument */
    if (!check_userop(user_dec,lval->tag,0,1,lval,&lval->tag))
      dec(lval);                /* decrease variable first */
    rvalue(lval);               /* and read the result into PRI */
    pc_sideeffect=TRUE;
    return FALSE;               /* result is no longer lvalue */
  case '~':                     /* ~ (one's complement) */
    if (hier2(lval))
      rvalue(lval);
    invert();                   /* bitwise NOT */
    lval->constval=~lval->constval;
    if (lval->ident==iVARIABLE || lval->ident==iARRAYCELL)
      lval->ident=iEXPRESSION;
    return FALSE;
  case '!':                     /* ! (logical negate) */
    if (hier2(lval))
      rvalue(lval);
    if (check_userop(lneg,lval->tag,0,1,NULL,&lval->tag)) {
      lval->ident=iEXPRESSION;
      lval->constval=0;
    } else {
      lneg();                   /* 0 -> 1,  !0 -> 0 */
      lval->constval=!lval->constval;
      lval->tag=pc_addtag("bool");
      if (lval->ident==iVARIABLE || lval->ident==iARRAYCELL)
        lval->ident=iEXPRESSION;
    } /* if */
    return FALSE;
  case '-':                     /* unary - (two's complement) */
    if (hier2(lval))
      rvalue(lval);
    /* make a special check for a constant expression with the tag of a
     * rational number, so that we can simple swap the sign of that constant.
     */
    if (lval->ident==iCONSTEXPR && lval->tag==sc_rationaltag && sc_rationaltag!=0) {
      if (rational_digits==0) {
        #if PAWN_CELL_SIZE==32
          float *f = (float *)&lval->constval;
        #elif PAWN_CELL_SIZE==64
          double *f = (double *)&lval->constval;
        #else
          #error Unsupported cell size
        #endif
        *f= - *f; /* this modifies lval->constval */
      } else {
        /* the negation of a fixed point number is just an integer negation */
        lval->constval=-lval->constval;
      } /* if */
    } else if (check_userop(neg,lval->tag,0,1,NULL,&lval->tag)) {
      lval->ident=iEXPRESSION;
      lval->constval=0;
    } else {
      neg();                    /* arithmic negation */
      lval->constval=-lval->constval;
      if (lval->ident==iVARIABLE || lval->ident==iARRAYCELL)
        lval->ident=iEXPRESSION;
    } /* if */
    return FALSE;
  case tLABEL:                  /* tagname override */
    tag=pc_addtag(st);
    lval->cmptag=tag;
    lvalue=hier2(lval);
    lval->tag=tag;
    return lvalue;
  case t__ADDRESSOF: {
    extern char *sc_tokens[];
    static const char allowed_sym_types[]="-variable, array, array cell, label or function-";
    paranthese=0;
    while (matchtoken('('))
      paranthese++;
    tok=lex(&val,&st);
    if (tok!=tSYMBOL)
      return error_suggest(20,st,NULL,estNONSYMBOL,tok);    /* invalid symbol name */
    sym=findloc(st);
    if (sym==NULL)
      sym=findglb(st,sSTATEVAR);
    if (sym==NULL) {
      return error_suggest(17,st,NULL,estSYMBOL,esfADDRESSOF);  /* undefined symbol */
    } else if ((sym->usage & uDEFINE)==0) {
      /* the symbol is defined after the point of its use,
         so the compiler can't know its address yet
       */
      return error(17,st);      /* undefined symbol (don't suggest other symbols) */
    } /* if */
    /* Mark the symbol as read, so the compiler won't throw it away
     * if it's only indirectly used from "__addressof" */
    markusage(sym,uREAD);
    clear_value(lval);
    lval->ident=iCONSTEXPR;
    switch (sym->ident) {
    case iVARIABLE:
    case iREFERENCE:
    case iARRAY:
    case iREFARRAY:
      if (sym->vclass==sLOCAL) {
        lval->ident=iEXPRESSION;
        address(sym,sPRI);
        break;
      } /* if */
      /* fallthrough */
    case iFUNCTN:
    case iLABEL:
      lval->constval=sym->addr;
      if (sym->ident==iFUNCTN) {
        if ((sym->usage & uNATIVE)!=0)
          error(1,allowed_sym_types,sc_tokens[teNATIVE-tFIRST]);
        break;
      } else if (sym->ident==iARRAY || sym->ident==iREFARRAY) {
        cell arrayidx=0,numoffsets=0,offsmul=1;
        int level;
        symbol *subsym=sym;
        for (level=0; matchtoken('['); level++) {
          if (subsym!=NULL) {
            if (level==subsym->dim.array.level && matchtoken(tSYMBOL)) {
              char *idxname;
              int cmptag=subsym->x.tags.index;
              tokeninfo(&val,&idxname);
              if (findconst(idxname,&cmptag)==NULL)
                error_suggest(80,idxname,NULL,estSYMBOL,esfCONST);  /* unknown symbol, or non-constant */
              else if (cmptag>1)
                error(91,idxname);                                  /* ambiguous constant */
            } else {
              int index,ident;
              cell cidx;
              stgget(&index,&cidx);     /* mark position in code generator */
              ident=expression(&val,&tag,NULL,TRUE);
              stgdel(index,cidx);       /* scratch generated code */
              if (ident!=iCONSTEXPR)
                error(8);               /* must be constant expression */
            } /* if */
            numoffsets+=offsmul;
            offsmul*=subsym->dim.array.length;
            arrayidx=(arrayidx*subsym->dim.array.length)+val;
            subsym=finddepend(subsym);
          }
          needtoken(']');
        } /* for */
        if (level>sym->dim.array.level+1)
          error(28,sym->name);    /* invalid subscript */
        while (subsym!=NULL) {
          numoffsets+=offsmul;
          offsmul*=subsym->dim.array.length;
          arrayidx*=arrayidx*subsym->dim.array.length;
          subsym=finddepend(subsym);
        } /* if */
        lval->constval+=(numoffsets-1+arrayidx)*(cell)sizeof(cell);
        ldconst(lval->constval,sPRI);
      } /* if */
      break;
    case iCONSTEXPR:
      error(1,allowed_sym_types,sc_tokens[teNUMERIC-tFIRST]);
      break;
    default:
      assert(0);
    } /* switch */
    while (paranthese--)
      needtoken(')');
    if (strchr((char*)pline,PREPROC_TERM)!=NULL)
      return error(93); /* "__addressof" operator is invalid in preprocessor directives */
    return FALSE;
  } /* case */
  case tDEFINED:
    paranthese=0;
    while (matchtoken('('))
      paranthese++;
    tok=lex(&val,&st);
    if (tok!=tSYMBOL)
      return error_suggest(20,st,NULL,estNONSYMBOL,tok);    /* illegal symbol name */
    sym=findloc(st);
    if (sym==NULL)
      sym=findglb(st,sSTATEVAR);
    if (sym!=NULL && sym->ident!=iFUNCTN && sym->ident!=iREFFUNC && (sym->usage & uDEFINE)==0)
      sym=NULL;                 /* symbol is not a function, it is in the table, but not "defined" */
    val= (sym!=NULL);
    if (!val && find_subst(st,strlen(st))!=NULL)
      val=1;
    clear_value(lval);
    lval->ident=iCONSTEXPR;
    lval->constval= val;
    lval->tag=pc_addtag("bool");
    ldconst(lval->constval,sPRI);
    while (paranthese--)
      needtoken(')');
    return FALSE;
  case tSIZEOF:
    paranthese=0;
    while (matchtoken('('))
      paranthese++;
    tok=lex(&val,&st);
    if (tok!=tSYMBOL)
      return error_suggest(20,st,NULL,estNONSYMBOL,tok);    /* illegal symbol name */
    sym=findloc(st);
    if (sym==NULL)
      sym=findglb(st,sSTATEVAR);
    if (sym==NULL)
      return error_suggest(17,st,NULL,estSYMBOL,esfVARCONST);   /* undefined symbol */
    if (sym->ident==iCONSTEXPR)
      error(39);                /* constant symbol has no size */
    else if (sym->ident==iFUNCTN || sym->ident==iREFFUNC)
      error(72);                /* "function" symbol has no size */
    else if ((sym->usage & uDEFINE)==0)
      return error_suggest(17,st,NULL,estSYMBOL,esfVARCONST);   /* undefined symbol (symbol is in the table, but it is "used" only) */
    clear_value(lval);
    lval->ident=iCONSTEXPR;
    lval->constval=1;           /* preset */
    if (sym->ident==iARRAY || sym->ident==iREFARRAY) {
      int level;
      symbol *idxsym=NULL;
      symbol *subsym=sym;
      for (level=0; matchtoken('['); level++) {
        idxsym=NULL;
        if (subsym!=NULL && level==subsym->dim.array.level && matchtoken(tSYMBOL)) {
          char *idxname;
          int cmptag=subsym->x.tags.index;
          tokeninfo(&val,&idxname);
          if ((idxsym=findconst(idxname,&cmptag))==NULL)
            error_suggest(80,idxname,NULL,estSYMBOL,esfCONST);  /* unknown symbol, or non-constant */
          else if (cmptag>1)
            error(91,idxname);  /* ambiguous constant */
        } /* if */
        needtoken(']');
        if (subsym!=NULL)
          subsym=finddepend(subsym);
      } /* for */
      if (level>sym->dim.array.level+1)
        error(28,sym->name);  /* invalid subscript */
      else if (level==sym->dim.array.level+1)
        lval->constval= (idxsym!=NULL && idxsym->dim.array.length>0) ? idxsym->dim.array.length : 1;
      else
        lval->constval=array_levelsize(sym,level);
      if (lval->constval==0 && strchr((char *)lptr,PREPROC_TERM)==NULL)
        error(224,sym->name);          /* indeterminate array size in "sizeof" expression */
    } /* if */
    ldconst(lval->constval,sPRI);
    while (paranthese--)
      needtoken(')');
    return FALSE;
  case tTAGOF:
    paranthese=0;
    while (matchtoken('('))
      paranthese++;
    tok=lex(&val,&st);
    if (tok!=tSYMBOL && tok!=tLABEL)
      return error_suggest(20,st,NULL,estNONSYMBOL,tok);    /* illegal symbol name */
    if (tok==tLABEL) {
      constvalue *tagsym=find_constval(&tagname_tab,st,0);
      tag=(int)((tagsym!=NULL) ? tagsym->value : 0);
    } else {
      sym=findloc(st);
      if (sym==NULL)
        sym=findglb(st,sSTATEVAR);
      if (sym==NULL)
        return error_suggest(17,st,NULL,estSYMBOL,esfNONLABEL); /* undefined symbol */
      if ((sym->usage & uDEFINE)==0)
        return error_suggest(17,st,NULL,estSYMBOL,esfNONLABEL); /* undefined symbol (symbol is in the table, but it is "used" only) */
      tag=sym->tag;
    } /* if */
    if (sym!=NULL && (sym->ident==iARRAY || sym->ident==iREFARRAY)) {
      int level;
      symbol *idxsym=NULL;
      symbol *subsym=sym;
      for (level=0; matchtoken('['); level++) {
        idxsym=NULL;
        if (subsym!=NULL && level==subsym->dim.array.level && matchtoken(tSYMBOL)) {
          char *idxname;
          int cmptag=subsym->x.tags.index;
          tokeninfo(&val,&idxname);
          if ((idxsym=findconst(idxname,&cmptag))==NULL)
            error_suggest(80,idxname,NULL,estSYMBOL,esfCONST);  /* unknown symbol, or non-constant */
          else if (cmptag>1)
            error(91,idxname);  /* ambiguous constant */
        } /* if */
        needtoken(']');
        if (subsym!=NULL)
          subsym=finddepend(subsym);
      } /* for */
      if (level>sym->dim.array.level+1)
        error(28,sym->name);  /* invalid subscript */
      else if (level==sym->dim.array.level+1 && idxsym!=NULL)
        tag=idxsym->x.tags.index;
    } /* if */
    if (tag!=0) {
      exporttag(tag);
      tag |= PUBLICTAG;
    } /* if */
    clear_value(lval);
    lval->ident=iCONSTEXPR;
    lval->constval=tag;
    ldconst(lval->constval,sPRI);
    while (paranthese--)
      needtoken(')');
    return FALSE;
  case tSTATE: {
    constvalue *automaton;
    constvalue *state;
    if (sc_getstateid(&automaton,&state)) {
      assert(automaton!=NULL);
      assert(automaton->index==0 && automaton->name[0]=='\0' || automaton->index>0);
      loadreg(automaton->value,sALT);
      assert(state!=NULL);
      ldconst(state->value,sPRI);
      ob_eq();
      clear_value(lval);
      lval->ident=iEXPRESSION;
      lval->tag=pc_addtag("bool");
    } /* if */
    return FALSE;
  } /* case */
  case t__EMIT:
    paranthese=matchtoken('(');
    emit_flags |= efEXPR;
    if (emit_stgbuf_idx==-1)
      emit_stgbuf_idx=stgidx;
    do {
      lex(&val,&st);
      emit_parse_line();
    } while ((paranthese!=0) && matchtoken(','));
    if (paranthese!=0)
      needtoken(')');
    emit_flags &= ~efEXPR;
    lval->ident=iEXPRESSION;
    pc_sideeffect=TRUE;
    return FALSE;
  case tSYMBOL:
    if (strcmp(st,"await")==0 && findloc("await")==NULL && findglb("await",sSTATEVAR)==NULL) {
      value va={0};
      int lv;
      sc_need_slice_rt=TRUE;
      sc_need_async_rt=TRUE;
      lv=hier2(&va);
      if (lv)
        rvalue(&va);
      pushreg(sPRI);
      call_slice_rt("__vm_task_await",1);
      clear_value(lval);
      lval->ident=iEXPRESSION;
      if (va.is_task) {
        lval->strict_type=va.task_inner_stype;
        lval->class_id=va.task_inner_class_id;
        lval->is_string=va.task_inner_is_string;
        lval->tag=va.task_inner_tag;
      } else if (va.strict_type==stTASK || va.strict_type==stANY || va.strict_type==stNONE) {
        lval->strict_type=stANY;
        lval->tag=0;
      } else {
        lval->strict_type=va.strict_type;
        lval->class_id=va.class_id;
        lval->is_string=va.is_string;
        lval->tag=va.tag;
      }
      pc_sideeffect=TRUE;
      return FALSE;
    }
    /* fallthrough */
  default:
    lexpush();
    lvalue=hier1(lval);
    /* check for postfix operators */
    if (matchtoken(';')) {
      /* Found a ';', do not look further for postfix operators */
      lexpush();                /* push ';' back after successful match */
      return lvalue;
    } else if (matchtoken(tTERM)) {
      /* Found a newline that ends a statement (this is the case when
       * semicolons are optional). Note that an explicit semicolon was
       * handled above. This case is similar, except that the token must
       * not be pushed back.
       */
      return lvalue;
    } else {
      tok=lex(&val,&st);
      switch (tok) {
      case tINC:                /* lval++ */
        if (!lvalue)
          return error(22);     /* must be lvalue */
        assert(lval->sym!=NULL);
        if ((lval->sym->usage & uCONST)!=0)
          return error(22);     /* assignment to const argument */
        /* on incrementing array cells, the address in PRI must be saved for
         * incremening the value, whereas the current value must be in PRI
         * on exit.
         */
        saveresult= (lval->ident==iARRAYCELL || lval->ident==iARRAYCHAR);
        if (saveresult)
          pushreg(sPRI);        /* save address in PRI */
        rvalue(lval);           /* read current value into PRI */
        if (saveresult)
          swap1();              /* save PRI on the stack, restore address in PRI */
        if (!check_userop(user_inc,lval->tag,0,1,lval,&lval->tag))
          inc(lval);            /* increase variable afterwards */
        if (saveresult)
          popreg(sPRI);         /* restore PRI (result of rvalue()) */
        pc_sideeffect=TRUE;
        return FALSE;           /* result is no longer lvalue */
      case tDEC:                /* lval-- */
        if (!lvalue)
          return error(22);     /* must be lvalue */
        assert(lval->sym!=NULL);
        if ((lval->sym->usage & uCONST)!=0)
          return error(22);     /* assignment to const argument */
        saveresult= (lval->ident==iARRAYCELL || lval->ident==iARRAYCHAR);
        if (saveresult)
          pushreg(sPRI);        /* save address in PRI */
        rvalue(lval);           /* read current value into PRI */
        if (saveresult)
          swap1();              /* save PRI on the stack, restore address in PRI */
        if (!check_userop(user_dec,lval->tag,0,1,lval,&lval->tag))
          dec(lval);            /* decrease variable afterwards */
        if (saveresult)
          popreg(sPRI);         /* restore PRI (result of rvalue()) */
        pc_sideeffect=TRUE;
        return FALSE;
      case tCHAR:               /* char (compute required # of cells */
        if (lval->ident==iCONSTEXPR) {
          lval->constval *= sCHARBITS/8;  /* from char to bytes */
          lval->constval = (lval->constval + sizeof(cell)-1) / sizeof(cell);
        } else {
          if (lvalue)
            rvalue(lval);       /* fetch value if not already in PRI */
          char2addr();          /* from characters to bytes */
          addconst(sizeof(cell)-1);     /* make sure the value is rounded up */
          addr2cell();          /* truncate to number of cells */
        } /* if */
        return FALSE;
      default:
        lexpush();
        return lvalue;
      } /* switch */
    } /* if */
  } /* switch */
}

/*  hier1
 *
 *  The highest hierarchy level: it looks for pointer and array indices
 *  and function calls.
 *  Generates code to fetch a pointer value if it is indexed and code to
 *  add to the pointer value or the array address (the address is already
 *  read at primary()). It also generates code to fetch a function address
 *  if that hasn't already been done at primary() (check lval[4]) and calls
 *  callfunction() to call the function.
 */
static int hier1(value *lval1)
{
  int lvalue,index,tok,symtok;
  cell val,cidx;
  value lval2={0};
  char *st;
  char close;
  symbol *sym;
  symbol dummysymbol,*cursym;   /* for changing the index tags in case of enumerated pseudo-arrays */

  lvalue=primary(lval1);
  symtok=(lval1->strict_type==stJSON || lval1->strict_type==stCLASS) ? 0 : tokeninfo(&val,&st);   /* get token read by primary() */
  cursym=lval1->sym;
restart:
  sym=cursym;
  if (matchtoken('[') || matchtoken('{') || matchtoken('(') || matchtoken('.')) {
    tok=tokeninfo(&val,&st);    /* get token read by matchtoken() */
    if (tok=='.') {
      char mname[sNAMEMAX+1];
      if (!needtoken(tSYMBOL))
        return FALSE;
      tokeninfo(&val,&st);
      assert(strlen(st)<=sNAMEMAX);
      strcpy(mname,st);
      if (lval1->strict_type==stJSON) {
        int kidx=litidx;
        const char *p=mname;
        cell key_lit_addr;
        sc_need_slice_rt=TRUE;
        sc_need_json_rt=TRUE;
        while (*p)
          litadd((cell)(unsigned char)*p++);
        litadd(0);
        key_lit_addr=(kidx+glb_declared)*(cell)sizeof(cell);
        if (lvalue)
          rvalue(lval1);
        pushreg(sPRI);          /* push json object handle */
        ldconst(key_lit_addr,sPRI);
        if (matchtoken('=')) {
          value vrhs={0};
          if (cursym!=NULL && cursym->own_mode!=owNONE)
            own_check_mutate(cursym);
          pushreg(sPRI);        /* push key cstr */
          if (hier14(&vrhs))
            rvalue(&vrhs);
          emit_json_wrap(&vrhs);
          pushreg(sPRI);        /* push val node */
          call_slice_rt("__json_obj_set_cstr",3);
          clear_value(lval1);
          lval1->ident=iEXPRESSION;
          lval1->strict_type=stJSON;
          lval1->is_json_elem=TRUE;
          pc_sideeffect=TRUE;
          return FALSE;
        } else {
          if (cursym!=NULL && cursym->own_mode!=owNONE)
            own_check_read(cursym);
          pushreg(sPRI);        /* push key cstr */
          call_slice_rt("__json_obj_get_cstr",2);
          clear_value(lval1);
          lval1->ident=iEXPRESSION;
          lval1->strict_type=stJSON;
          lval1->is_json_elem=TRUE;
          lvalue=FALSE;
          cursym=NULL;
          goto restart;
        }
      } else if (lval1->strict_type==stCLASS) {
        class_info_t *cls=oop_find_class_by_id(lval1->class_id);
        if (cls==NULL) {
          error(29);
          return FALSE;
        }
        sc_need_slice_rt=TRUE;
        if (matchtoken('(')) {
          /* Method call: obj.Method(args...) */
          class_method_t *m=oop_find_method(cls,mname);
          symbol *msym;
          if (cursym!=NULL && cursym->own_mode!=owNONE)
            own_check_read(cursym);
          if (m==NULL) {
            error(17,mname);
            return FALSE;
          }
          if (m->is_private && sc_cur_class_id!=m->owner_class_id)
            error(95,mname,cls->name);
          msym=findglb(m->mangled,sGLOBAL);
          if (msym==NULL) {
            error(17,mname);
            return FALSE;
          }
          if (lvalue)
            rvalue(lval1);
          pushreg(sPRI);
          call_slice_rt("__oop_push_this",1);
          sc_method_has_this=TRUE;
          if (m->is_virtual) {
            int devirt=FALSE;
            if (pc_optimize>sOPTIMIZE_NONE && lval1->exact_class_id>0) {
              class_info_t *ecls=oop_find_class_by_id(lval1->exact_class_id);
              if (ecls!=NULL && !ecls->is_interface) {
                class_method_t *em=oop_find_method(ecls,mname);
                if (em!=NULL) {
                  symbol *esym=findglb(em->mangled,sGLOBAL);
                  if (esym!=NULL) {
                    msym=esym;
                    devirt=TRUE;
                    if (sc_status==statWRITE)
                      opt_stats.devirt_hits++;
                  }
                }
              }
            }
            if (!devirt) {
              sc_vdisp_cls=cls;
              sc_vdisp_method=m->name;
            }
          }
          callfunction(msym,lval1,TRUE);
          lvalue=FALSE;
          cursym=NULL;
          goto restart;
        } else {
          /* Field access: obj.field (lvalue iARRAYCELL at obj + offset*sizeof(cell)) */
          class_field_t *f=oop_find_field(cls,mname);
          if (f==NULL) {
            error(17,mname);
            return FALSE;
          }
          if (f->is_private && sc_cur_class_id!=f->owner_class_id)
            error(95,mname,cls->name);
          if (cursym!=NULL && cursym->own_mode!=owNONE)
            own_check_read(cursym);
          if (lvalue)
            rvalue(lval1);
          addconst((cell)f->offset*(cell)sizeof(cell));
          clear_value(lval1);
          lval1->ident=iARRAYCELL;
          lval1->tag=f->tag;
          lval1->is_string=f->is_string;
          lval1->strict_type=f->strict_type;
          lval1->class_id=f->field_class_id;
          lval1->sym=cursym;
          lvalue=TRUE;
          goto restart;
        }
      } else {
        error(29);
        return FALSE;
      }
    } /* if (tok=='.') */
    if ((lval1->is_slice || lval1->is_string) && tok=='[') {
      int elem_tag = lval1->tag;
      int was_string = lval1->is_string;
      sc_need_slice_rt = TRUE;
      if (lvalue)
        rvalue(lval1);          /* load slice/string handle into PRI */
      pushreg(sPRI);            /* push handle */
      if (matchtoken(':')) {
        /* s[:high] or s[:] */
        ldconst(0, sPRI);
        pushreg(sPRI);          /* low = 0 */
        if (matchtoken(']')) {
          call_slice_rt(was_string ? "__str_sub_end" : "__slice_sub_end", 2);
        } else {
          if (hier14(&lval2))
            rvalue(&lval2);
          needtoken(']');
          pushreg(sPRI);
          call_slice_rt(was_string ? "__str_sub" : "__slice_sub", 3);
        } /* if */
        clear_value(lval1);
        lval1->ident = iEXPRESSION;
        lval1->tag = elem_tag;
        lval1->is_slice = (char)!was_string;
        lval1->is_string = (char)was_string;
        lvalue = FALSE;
        cursym = NULL;
        goto restart;
      } /* if */
      if (hier14(&lval2))
        rvalue(&lval2);
      if (matchtoken(':')) {
        /* s[low:high] or s[low:] */
        pushreg(sPRI);          /* low */
        if (matchtoken(']')) {
          call_slice_rt(was_string ? "__str_sub_end" : "__slice_sub_end", 2);
        } else {
          if (hier14(&lval2))
            rvalue(&lval2);
          needtoken(']');
          pushreg(sPRI);
          call_slice_rt(was_string ? "__str_sub" : "__slice_sub", 3);
        } /* if */
        clear_value(lval1);
        lval1->ident = iEXPRESSION;
        lval1->tag = elem_tag;
        lval1->is_slice = (char)!was_string;
        lval1->is_string = (char)was_string;
        lvalue = FALSE;
        cursym = NULL;
        goto restart;
      } /* if */
      needtoken(']');
      /* s[i] */
      pushreg(sPRI);            /* index */
      call_slice_rt("__slice_idx", 2);
      lval1->ident = iARRAYCELL;
      lval1->tag = elem_tag;
      lval1->is_slice = FALSE;
      lval1->is_string = FALSE;
      lval1->strict_type = stNONE;
      lval1->own_expr = oexNONE;
      lval1->own_sym = NULL;
      lval1->sym = cursym;
      return TRUE;
    } /* if */
    if (lval1->strict_type==stJSON && tok=='[') {
      int is_str_key, is_cstr_key;
      sc_need_slice_rt = TRUE;
      sc_need_json_rt = TRUE;
      if (lvalue)
        rvalue(lval1);          /* load json container handle into PRI */
      pushreg(sPRI);            /* push container handle */
      if (hier14(&lval2))
        rvalue(&lval2);         /* evaluate key or index into PRI */
      needtoken(']');
      is_str_key = lval2.is_string;
      is_cstr_key = (!lval2.is_string && (lval2.ident==iARRAY || lval2.ident==iREFARRAY));
      if (matchtoken('=')) {
        value vrhs = {0};
        if (cursym!=NULL && cursym->own_mode!=owNONE)
          own_check_mutate(cursym);
        pushreg(sPRI);          /* push key/index */
        if (hier14(&vrhs))
          rvalue(&vrhs);
        emit_json_wrap(&vrhs);
        pushreg(sPRI);          /* push wrapped value node */
        call_slice_rt(is_str_key ? "__json_obj_set" : (is_cstr_key ? "__json_obj_set_cstr" : "__json_arr_set"), 3);
        clear_value(lval1);
        lval1->ident = iEXPRESSION;
        lval1->strict_type = stJSON;
        lval1->is_json_elem = TRUE;
        pc_sideeffect = TRUE;
        return FALSE;
      } else {
        if (cursym!=NULL && cursym->own_mode!=owNONE)
          own_check_read(cursym);
        pushreg(sPRI);          /* push key/index */
        call_slice_rt(is_str_key ? "__json_obj_get" : (is_cstr_key ? "__json_obj_get_cstr" : "__json_arr_get"), 2);
        clear_value(lval1);
        lval1->ident = iEXPRESSION;
        lval1->strict_type = stJSON;
        lval1->is_json_elem = TRUE;
        lvalue = FALSE;
        cursym = NULL;
        goto restart;
      } /* if */
    } /* if */
    if (sym==NULL && symtok!=tSYMBOL) {
      /* we do not have a valid symbol and we appear not to have read a valid
       * symbol name (so it is unlikely that we would have read a name of an
       * undefined symbol) */
      error(29);                /* expression error, assumed 0 */
      lexpush();                /* analyse '(', '{' or '[' again later */
      return FALSE;
    } /* if */
    if (tok=='[' || tok=='{') { /* subscript */
      close = (char)((tok=='[') ? ']' : '}');
      if (sym==NULL) {  /* sym==NULL if lval is a constant or a literal */
        error(28,"<no variable>");  /* cannot subscript */
        needtoken(close);
        return FALSE;
      } else if (sym->ident!=iARRAY && sym->ident!=iREFARRAY){
        error_suggest(28,sym->name,NULL,estSYMBOL,esfARRAY);/* cannot subscript, variable is not an array */
        needtoken(close);
        return FALSE;
      } else if (sym->dim.array.level>0 && close!=']') {
        error(51);      /* invalid subscript, must use [ ] */
        needtoken(close);
        return FALSE;
      } /* if */
      /* set the tag to match (enumeration fields as indices) */
      lval2.cmptag=sym->x.tags.index;
      stgget(&index,&cidx);     /* mark position in code generator */
      pushreg(sPRI);            /* save base address of the array */
      if (hier14(&lval2))       /* create expression for the array index */
        rvalue(&lval2);
      if (lval2.ident==iARRAY || lval2.ident==iREFARRAY)
        error(33,lval2.sym->name);      /* array must be indexed */
      needtoken(close);
      check_tagmismatch(sym->x.tags.index,lval2.tag,TRUE,-1);
      if (lval2.ident==iCONSTEXPR) {    /* constant expression */
        stgdel(index,cidx);             /* scratch generated code */
        if (lval1->arrayidx!=NULL) {    /* keep constant index, for checking */
          assert(sym->dim.array.level>=0 && sym->dim.array.level<sDIMEN_MAX);
          lval1->arrayidx[sym->dim.array.level]=lval2.constval;
        } /* if */
        if (close==']') {
          /* normal array index */
          if (lval2.constval<0 || (sym->dim.array.length!=0 && sym->dim.array.length<=lval2.constval))
            error(32,sym->name);        /* array index out of bounds */
          if (lval2.constval!=0) {
            /* don't add offsets for zero subscripts */
            #if PAWN_CELL_SIZE==16
              ldconst(lval2.constval<<1,sALT);
            #elif PAWN_CELL_SIZE==32
              ldconst(lval2.constval<<2,sALT);
            #elif PAWN_CELL_SIZE==64
              ldconst(lval2.constval<<3,sALT);
            #else
              #error Unsupported cell size
            #endif
            ob_add();
          } /* if */
        } else {
          /* character index */
            if (lval2.constval<0
                || (sym->dim.array.length!=0
                    && sym->dim.array.length*((8*sizeof(cell))/sCHARBITS)<=(ucell)lval2.constval))
            error(32,sym->name);        /* array index out of bounds */
          if (lval2.constval!=0) {
            /* don't add offsets for zero subscripts */
            #if sCHARBITS==16
              ldconst(lval2.constval<<1,sALT);/* 16-bit character */
            #else
              ldconst(lval2.constval,sALT);   /* 8-bit character */
            #endif
            ob_add();
          } /* if */
          charalign();                  /* align character index into array */
        } /* if */
        /* if the array index is a field from an enumeration, get the tag name
         * from the field and save the size of the field too.
         */
        assert(lval2.sym==NULL || lval2.sym->dim.array.level==0);
        if (lval2.sym!=NULL && lval2.sym->dim.array.length>0 && sym->dim.array.level==0) {
          lval1->tag=lval2.sym->x.tags.index;
          lval1->constval=lval2.sym->dim.array.length;
        } /* if */
      } else {
        /* array index is not constant */
        lval1->arrayidx=NULL;           /* reset, so won't be checked */
        if (close==']') {
          if (sym->dim.array.length!=0)
            ffbounds(sym->dim.array.length-1);  /* run time check for array bounds */
          cell2addr();  /* normal array index */
        } else {
          if (sym->dim.array.length!=0)
            ffbounds(sym->dim.array.length*((sizeof(cell)*8)/sCHARBITS)-1);
          char2addr();  /* character array index */
        } /* if */
        popreg(sALT);
        ob_add();       /* base address was popped into secondary register */
        if (close!=']')
          charalign();  /* align character index into array */
      } /* if */
      /* the indexed item may be another array (multi-dimensional arrays) */
      assert(cursym==sym && sym!=NULL); /* should still be set */
      if (sym->dim.array.level>0) {
        assert(close==']');     /* checked earlier */
        assert(cursym==lval1->sym);
        /* read the offset to the subarray and add it to the current address */
        lval1->ident=iARRAYCELL;
        pushreg(sPRI);          /* the optimizer makes this to a MOVE.alt */
        rvalue(lval1);
        popreg(sALT);
        ob_add();
        /* adjust the "value" structure and find the referenced array */
        lval1->ident=iREFARRAY;
        lval1->sym=finddepend(sym);
        assert(lval1->sym!=NULL);
        assert(lval1->sym->dim.array.level==sym->dim.array.level-1);
        cursym=lval1->sym;
        /* try to parse subsequent array indices */
        lvalue=FALSE;   /* for now, a iREFARRAY is no lvalue */
        goto restart;
      } /* if */
      assert(sym->dim.array.level==0);
      /* set type to fetch... INDIRECTLY */
      lval1->ident= (char)((close==']') ? iARRAYCELL : iARRAYCHAR);
      /* if the array index is a field from an enumeration, get the tag name
       * from the field and save the size of the field too. Otherwise, the
       * tag is the one from the array symbol.
       */
      if (lval2.ident==iCONSTEXPR && lval2.sym!=NULL
          && lval2.sym->dim.array.length>0 && sym->dim.array.level==0)
      {
        lval1->tag=lval2.sym->x.tags.index;
        lval1->constval=lval2.sym->dim.array.length;
        if (lval2.tag==sym->x.tags.index && lval1->constval>1 && matchtoken('[')) {
          /* an array indexed with an enumeration field may be considered a sub-array */
          lexpush();
          lvalue=FALSE;   /* for now, a iREFARRAY is no lvalue */
          lval1->ident=iREFARRAY;
          /* initialize a dummy symbol, which is a copy of the current symbol,
           * but with an adjusted index tag
           */
          assert(sym!=NULL);
          dummysymbol=*sym;
          /* get the tag of the root of the enumeration */
          assert(lval2.sym!=NULL);
          dummysymbol.x.tags.index=lval2.sym->x.tags.field;
          dummysymbol.dim.array.length=lval2.sym->dim.array.length;
          cursym=&dummysymbol;
          /* recurse */
          goto restart;
        } /* if */
      } else {
        assert(sym!=NULL);
        if (cursym!=&dummysymbol)
          lval1->tag=sym->tag;
        lval1->constval=0;
      } /* if */
      /* a cell in an array is an lvalue, a character in an array is not
       * always a *valid* lvalue */
      return TRUE;
    } else {            /* tok=='(' -> function(...) */
      assert(tok=='(');
      if (sym==NULL
          || (sym->ident!=iFUNCTN && sym->ident!=iREFFUNC))
      {
        if (sym==NULL && sc_status==statFIRST) {
          /* could be a "use before declaration"; in that case, create a stub
           * function so that the usage can be marked.
           */
          sym=fetchfunc(lastsymbol,0);
          if (sym==NULL)
            error(103); /* insufficient memory */
          markusage(sym,uREAD);
        } else {
          return error(12);           /* invalid function call */
        } /* if */
      } else if ((sym->usage & uMISSING)!=0) {
        char symname[2*sNAMEMAX+16];  /* allow space for user defined operators */
        funcdisplayname(symname,sym->name);
        error(4,symname);             /* function not defined */
      } /* if */
      callfunction(sym,lval1,TRUE);
      return FALSE;             /* result of function call is no lvalue */
    } /* if */
  } /* if */
  if (sym!=NULL && lval1->ident==iFUNCTN) {
    assert(sym->ident==iFUNCTN);
    if (sc_allowproccall) {
      callfunction(sym,lval1,FALSE);
    } else {
      lval1->sym=NULL;
      lval1->ident=iEXPRESSION;
      lval1->constval=0;
      lval1->tag=0;
      error(76);                /* invalid function call, or syntax error */
    } /* if */
    return FALSE;
  } /* if */
  return lvalue;
}

/*  primary
 *
 *  Returns 1 if the operand is an lvalue (everything except arrays, functions
 *  constants and -of course- errors).
 *  Generates code to fetch the address of arrays. Code for constants is
 *  already generated by constant().
 *  This routine first clears the entire lval array (all fields are set to 0).
 *
 *  Global references: sc_intest  (may be altered, but restored upon termination)
 */
static int primary(value *lval)
{
  char *st;
  int lvalue,tok;
  cell val;
  symbol *sym;

  if (matchtoken('(')){         /* sub-expression - (expression,...) */
    PUSHSTK_I(sc_intest);
    PUSHSTK_I(sc_allowtags);

    sc_intest=FALSE;            /* no longer in "test" expression */
    sc_allowtags=TRUE;          /* allow tagnames to be used in parenthesized expressions */
    sc_allowproccall=FALSE;
    do
      lvalue=hier14(lval);
    while (matchtoken(','));
    needtoken(')');
    lexclr(FALSE);              /* clear lex() push-back, it should have been
                                 * cleared already by needtoken() */
    sc_allowtags=(short)POPSTK_I();
    sc_intest=(short)POPSTK_I();
    return lvalue;
  } /* if */

  clear_value(lval);    /* clear lval */
  tok=lex(&val,&st);
  if (tok==tSYMBOL) {
    char qualname[sNAMEMAX+1];
    int has_ns=lex_qualified_symbol(qualname,sizeof qualname,st);
    int cmptag=lval->cmptag;
    symbol *csym=findconst(qualname,&cmptag);
    if (csym!=NULL) {
      if (cmptag>1)
        error(91,csym->name);  /* ambiguity: multiple matching constants (different tags) */
      lval->constval=csym->addr;
      ldconst(lval->constval,sPRI);
      lval->ident=iCONSTEXPR;
      lval->tag=csym->tag;
      lval->sym=csym;
      markusage(csym,uREAD);
      return FALSE;
    } /* if */
    (void)has_ns;
    /* lastsymbol is char[sNAMEMAX+1], lex() should have truncated any symbol
     * to sNAMEMAX significant characters */
    assert(strlen(qualname)<sizeof lastsymbol);
    strcpy(lastsymbol,qualname);
    st=lastsymbol;
  } /* if */
  if (tok==tSYMBOL) {
    /* first look for a local variable */
    if ((sym=findloc(st))!=0) {
      if (sym->ident==iLABEL) {
        error(29);          /* expression error, assumed 0 */
        ldconst(0,sPRI);    /* load 0 */
        return FALSE;       /* return 0 for labels (expression error) */
      } /* if */
      if ((sym->usage & uDEFINE)==0)
        error_suggest(17,st,NULL,estSYMBOL,esfVARCONST);    /* undefined symbol */
      lval->sym=sym;
      lval->ident=sym->ident;
      lval->tag=sym->tag;
      lval->is_slice=(char)((sym->flags & flagSLICE)!=0);
      lval->is_string=(char)((sym->flags & flagSTRING)!=0);
      lval->strict_type=sym->strict_type;
      lval->class_id=sym->class_id;
      if (sym->own_mode!=owNONE) {
        lval->own_expr=oexVAR;
        lval->own_sym=sym;
      }
      if (sym->ident==iARRAY || sym->ident==iREFARRAY) {
        address(sym,sPRI);  /* get starting address in primary register */
        return FALSE;       /* return 0 for array (not lvalue) */
      } else {
        return TRUE;        /* return 1 if lvalue (not label or array) */
      } /* if */
    } /* if */
    /* now try a global variable */
    if ((sym=findglb(st,sSTATEVAR))!=0) {
      if (sym->ident==iFUNCTN || sym->ident==iREFFUNC) {
        /* if the function is only in the table because it was inserted as a
         * stub in the first pass (i.e. it was "used" but never declared or
         * implemented, issue an error
         */
        if ((sym->usage & uPROTOTYPED)==0)
          error_suggest(17,st,NULL,estSYMBOL,esfFUNCTION);  /* undefined symbol */
      } else {
        if ((sym->usage & uDEFINE)==0)
          error_suggest(17,st,NULL,estSYMBOL,esfVARCONST);  /* undefined symbol */
        lval->sym=sym;
        lval->ident=sym->ident;
        lval->tag=sym->tag;
        lval->is_slice=(char)((sym->flags & flagSLICE)!=0);
        lval->is_string=(char)((sym->flags & flagSTRING)!=0);
        lval->strict_type=sym->strict_type;
        lval->class_id=sym->class_id;
        if (sym->exact_class_id>0 && sym->vclass==sLOCAL &&
            ((sym->own_mode==owOWNED || (sym->usage & uCONST)!=0) ||
             (sc_loop_depth==0 && (curfunc==NULL || (curfunc->flags & flagHASGOTO)==0)))) {
          lval->exact_class_id=sym->exact_class_id;
        }
        if (sym->own_mode!=owNONE) {
          lval->own_expr=oexVAR;
          lval->own_sym=sym;
        }
        if (sym->ident==iARRAY || sym->ident==iREFARRAY) {
          address(sym,sPRI);    /* get starting address in primary register */
          return FALSE;         /* return 0 for array (not lvalue) */
        } else {
          return TRUE;          /* return 1 if lvalue (not function or array) */
        } /* if */
      } /* if */
    } else {
      if (strcmp(st,"string")==0 && matchtoken('(')) {
        value vs;
        sc_need_slice_rt=TRUE;
        if (hier14(&vs))
          rvalue(&vs);
        needtoken(')');
        if (!vs.is_string) {
          pushreg(sPRI);
          call_slice_rt("__str_from_cstr",1);
        } /* if */
        lval->ident=iEXPRESSION;
        lval->tag=0;
        lval->is_string=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"nil")==0) {
        ldconst(0,sPRI);
        lval->ident=iCONSTEXPR;
        lval->constval=0;
        lval->tag=0;
        lval->is_slice=FALSE;
        return FALSE;
      } /* if */
      if (strcmp(st,"make")==0 && matchtoken('(')) {
        int elem_tag=pc_addtag(NULL);
        value vlen,vcap;
        sc_need_slice_rt=TRUE;
        needtoken('[');
        needtoken(']');
        if (elem_tag==0 && matchtoken(tSYMBOL)) {
          char *tstr;
          cell tval;
          tokeninfo(&tval,&tstr);
          if (strcmp(tstr,"int")!=0 && strcmp(tstr,"cell")!=0 && strcmp(tstr,"_")!=0) {
            constvalue *tcv=find_constval(&tagname_tab,tstr,0);
            if (tcv!=NULL)
              elem_tag=(int)tcv->value;
          } /* if */
        } /* if */
        needtoken(',');
        if (hier14(&vlen))
          rvalue(&vlen);
        pushreg(sPRI);
        if (matchtoken(',')) {
          if (hier14(&vcap))
            rvalue(&vcap);
          pushreg(sPRI);
          needtoken(')');
          call_slice_rt("__slice_make2",2);
        } else {
          needtoken(')');
          call_slice_rt("__slice_make1",1);
        } /* if */
        lval->ident=iEXPRESSION;
        lval->tag=elem_tag;
        lval->is_slice=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"append")==0 && matchtoken('(')) {
        value vs,velem;
        int count=0;
        sc_need_slice_rt=TRUE;
        if (hier14(&vs))
          rvalue(&vs);
        pushreg(sPRI);
        needtoken(',');
        do {
          if (hier14(&velem))
            rvalue(&velem);
          pushreg(sPRI);
          count++;
        } while (matchtoken(','));
        needtoken(')');
        ldconst(count,sPRI);
        pushreg(sPRI);
        call_slice_rt("__slice_append_rev",count+2);
        lval->ident=iEXPRESSION;
        lval->tag=vs.tag;
        lval->is_slice=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"move")==0 && matchtoken('(')) {
        char vname[sNAMEMAX+1];
        symbol *msym;
        if (!needtoken(tSYMBOL))
          return FALSE;
        tokeninfo(&val,&st);
        assert(strlen(st)<=sNAMEMAX);
        strcpy(vname,st);
        needtoken(')');
        msym=findloc(vname);
        if (msym==NULL)
          msym=findglb(vname,sSTATEVAR);
        if (msym==NULL) {
          error(17,vname);
          return FALSE;
        }
        {
          value tv={0};
          tv.sym=msym;
          tv.ident=msym->ident;
          if (msym->ident==iVARIABLE || msym->ident==iREFERENCE)
            rvalue(&tv);
        }
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->sym=msym;
        lval->tag=msym->tag;
        lval->is_slice=(char)((msym->flags & flagSLICE)!=0);
        lval->is_string=(char)((msym->flags & flagSTRING)!=0);
        lval->strict_type=msym->strict_type;
        lval->class_id=msym->class_id;
        lval->own_expr=oexMOVE;
        lval->own_sym=msym;
        markusage(msym,uREAD);
        return FALSE;
      } /* if (move) */
      if (strcmp(st,"clone")==0 && matchtoken('(')) {
        value vc={0};
        int lv=hier14(&vc);
        needtoken(')');
        if (vc.own_sym!=NULL) {
          own_check_clone(vc.own_sym);
        } else if (vc.strict_type==stCLASS) {
          class_info_t *ccls=oop_find_class_by_id(vc.class_id);
          if (ccls==NULL || ccls->is_interface)
            error(314);
        } else if (vc.strict_type!=stJSON && !vc.is_string && !vc.is_slice) {
          error(314);
        }
        if (lv)
          rvalue(&vc);
        pushreg(sPRI);
        own_emit_clone_ex(vc.strict_type,vc.class_id,vc.is_slice,vc.is_string);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->tag=vc.tag;
        lval->is_slice=vc.is_slice;
        lval->is_string=vc.is_string;
        lval->strict_type=vc.strict_type;
        lval->class_id=vc.class_id;
        lval->own_expr=oexCLONE;
        lval->own_sym=NULL;
        if (vc.sym!=NULL)
          markusage(vc.sym,uREAD);
        return FALSE;
      } /* if (clone) */
      if (strcmp(st,"super")==0 && matchtoken('.')) {
        class_info_t *cur_cls=oop_find_class_by_id(sc_cur_class_id);
        class_info_t *pcls=(cur_cls!=NULL) ? oop_find_class_by_id(cur_cls->parent_id) : NULL;
        symbol *thissym=findloc("this");
        char mname[sNAMEMAX+1];
        class_method_t *pm;
        symbol *msym;
        if (pcls==NULL || thissym==NULL || !needtoken(tSYMBOL)) {
          error(29);
          return FALSE;
        }
        tokeninfo(&val,&st);
        assert(strlen(st)<=sNAMEMAX);
        strcpy(mname,st);
        pm=oop_find_method(pcls,mname);
        if (pm==NULL) {
          error(17,mname);
          return FALSE;
        }
        if (pm->is_private && sc_cur_class_id!=pm->owner_class_id)
          error(95,mname,pcls->name);
        msym=findglb(pm->mangled,sGLOBAL);
        if (msym==NULL || !needtoken('(')) {
          error(17,mname);
          return FALSE;
        }
        sc_need_slice_rt=TRUE;
        {
          value tv={0};
          tv.sym=thissym;
          tv.ident=iVARIABLE;
          rvalue(&tv);
        }
        pushreg(sPRI);
        call_slice_rt("__oop_push_this",1);
        sc_method_has_this=TRUE;
        callfunction(msym,lval,TRUE);
        return FALSE;
      } /* if (super.Method) */
      if (strcmp(st,"super")==0 && matchtoken('(')) {
        class_info_t *cur_cls=oop_find_class_by_id(sc_cur_class_id);
        class_info_t *pcls=(cur_cls!=NULL) ? oop_find_class_by_id(cur_cls->parent_id) : NULL;
        symbol *thissym=findloc("this");
        if (pcls==NULL || !pcls->has_constructor || thissym==NULL) {
          error(29);
          return FALSE;
        }
        {
          symbol *csym=findglb(pcls->ctor_mangled,sGLOBAL);
          if (csym==NULL) {
            error(17,pcls->ctor_mangled);
            return FALSE;
          }
          sc_need_slice_rt=TRUE;
          {
            value tv={0};
            tv.sym=thissym;
            tv.ident=iVARIABLE;
            rvalue(&tv);
          }
          pushreg(sPRI);
          call_slice_rt("__oop_push_this",1);
          sc_method_has_this=TRUE;
          callfunction(csym,lval,TRUE);
          return FALSE;
        }
      } /* if */
      if (strcmp(st,"null")==0) {
        sc_need_slice_rt=TRUE;
        sc_need_json_rt=TRUE;
        call_slice_rt("__json_null",0);
        lval->ident=iEXPRESSION;
        lval->strict_type=stJSON;
        lval->is_json_elem=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"readFile")==0 && matchtoken('(')) {
        value vp={0};
        int lv;
        sc_need_slice_rt=TRUE;
        sc_need_file_rt=TRUE;
        lv=hier14(&vp);
        needtoken(')');
        if (vp.own_sym!=NULL && vp.own_sym->own_mode!=owNONE)
          own_check_read(vp.own_sym);
        if (vp.is_string) {
          if (lv)
            rvalue(&vp);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        } else if (vp.strict_type==stJSON) {
          sc_need_json_rt=TRUE;
          if (lv)
            rvalue(&vp);
          pushreg(sPRI);
          call_slice_rt("__json_to_str",1);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        } else if (vp.ident!=iARRAY && vp.ident!=iREFARRAY) {
          error(35,1);
        }
        pushreg(sPRI);
        call_slice_rt("__file_read",1);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->tag=0;
        lval->is_string=TRUE;
        lval->strict_type=stSTRING;
        lval->is_file_read=TRUE;
        lval->own_expr=oexFRESH;
        lval->own_sym=NULL;
        pc_sideeffect=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"writeFile")==0 && matchtoken('(')) {
        value vp={0}, vc={0};
        int lvp, lvc;
        sc_need_slice_rt=TRUE;
        sc_need_file_rt=TRUE;
        lvp=hier14(&vp);
        if (vp.own_sym!=NULL && vp.own_sym->own_mode!=owNONE)
          own_check_read(vp.own_sym);
        if (vp.is_string) {
          if (lvp)
            rvalue(&vp);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        } else if (vp.strict_type==stJSON) {
          sc_need_json_rt=TRUE;
          if (lvp)
            rvalue(&vp);
          pushreg(sPRI);
          call_slice_rt("__json_to_str",1);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        } else if (vp.ident!=iARRAY && vp.ident!=iREFARRAY) {
          error(35,1);
        }
        pushreg(sPRI);
        needtoken(',');
        lvc=hier14(&vc);
        needtoken(')');
        if (vc.own_sym!=NULL && vc.own_sym->own_mode!=owNONE)
          own_check_read(vc.own_sym);
        if (vc.strict_type==stJSON) {
          sc_need_json_rt=TRUE;
          if (lvc)
            rvalue(&vc);
          pushreg(sPRI);
          call_slice_rt("__json_stringify",1);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        } else if (vc.is_string) {
          if (lvc)
            rvalue(&vc);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        } else if (vc.ident!=iARRAY && vc.ident!=iREFARRAY) {
          sc_need_json_rt=TRUE;
          if (lvc)
            rvalue(&vc);
          emit_json_wrap(&vc);
          pushreg(sPRI);
          call_slice_rt("__json_stringify",1);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        }
        pushreg(sPRI);
        call_slice_rt("__file_write",2);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->tag=pc_addtag("bool");
        lval->strict_type=stBOOL;
        pc_sideeffect=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"readFileAsync")==0 && matchtoken('(')) {
        value vp={0};
        int lv;
        sc_need_slice_rt=TRUE;
        sc_need_async_rt=TRUE;
        if (!pc_vm_native)
          sc_need_file_rt=TRUE;
        lv=hier14(&vp);
        needtoken(')');
        if (vp.own_sym!=NULL && vp.own_sym->own_mode!=owNONE)
          own_check_read(vp.own_sym);
        if (vp.is_string) {
          if (lv)
            rvalue(&vp);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        } else if (vp.strict_type==stJSON) {
          sc_need_json_rt=TRUE;
          if (lv)
            rvalue(&vp);
          pushreg(sPRI);
          call_slice_rt("__json_to_str",1);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        } else if (vp.ident!=iARRAY && vp.ident!=iREFARRAY) {
          error(35,1);
        }
        pushreg(sPRI);
        call_slice_rt("__vm_file_read_async",1);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->strict_type=stTASK;
        lval->is_task=TRUE;
        lval->task_inner_stype=stSTRING;
        lval->task_inner_is_string=TRUE;
        pc_sideeffect=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"writeFileAsync")==0 && matchtoken('(')) {
        value vp={0}, vc={0};
        int lvp, lvc;
        sc_need_slice_rt=TRUE;
        sc_need_async_rt=TRUE;
        if (!pc_vm_native)
          sc_need_file_rt=TRUE;
        lvp=hier14(&vp);
        if (vp.own_sym!=NULL && vp.own_sym->own_mode!=owNONE)
          own_check_read(vp.own_sym);
        if (vp.is_string) {
          if (lvp)
            rvalue(&vp);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        } else if (vp.strict_type==stJSON) {
          sc_need_json_rt=TRUE;
          if (lvp)
            rvalue(&vp);
          pushreg(sPRI);
          call_slice_rt("__json_to_str",1);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        } else if (vp.ident!=iARRAY && vp.ident!=iREFARRAY) {
          error(35,1);
        }
        pushreg(sPRI);
        needtoken(',');
        lvc=hier14(&vc);
        needtoken(')');
        if (vc.own_sym!=NULL && vc.own_sym->own_mode!=owNONE)
          own_check_read(vc.own_sym);
        if (vc.strict_type==stJSON) {
          sc_need_json_rt=TRUE;
          if (lvc)
            rvalue(&vc);
          pushreg(sPRI);
          call_slice_rt("__json_stringify",1);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        } else if (vc.is_string) {
          if (lvc)
            rvalue(&vc);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        } else if (vc.ident!=iARRAY && vc.ident!=iREFARRAY) {
          sc_need_json_rt=TRUE;
          if (lvc)
            rvalue(&vc);
          emit_json_wrap(&vc);
          pushreg(sPRI);
          call_slice_rt("__json_stringify",1);
          pushreg(sPRI);
          call_slice_rt("__str_cstr",1);
        }
        pushreg(sPRI);
        call_slice_rt("__vm_file_write_async",2);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->strict_type=stTASK;
        lval->is_task=TRUE;
        lval->task_inner_stype=stBOOL;
        lval->task_inner_tag=pc_addtag("bool");
        pc_sideeffect=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"delay")==0 && matchtoken('(')) {
        value vms={0};
        sc_need_slice_rt=TRUE;
        sc_need_async_rt=TRUE;
        if (hier14(&vms))
          rvalue(&vms);
        needtoken(')');
        pushreg(sPRI);
        call_slice_rt("__vm_task_delay",1);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->strict_type=stTASK;
        pc_sideeffect=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"task_new")==0 && matchtoken('(')) {
        needtoken(')');
        sc_need_slice_rt=TRUE;
        sc_need_async_rt=TRUE;
        call_slice_rt("__vm_task_new",0);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->strict_type=stTASK;
        pc_sideeffect=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"task_resolved")==0 && matchtoken('(')) {
        value vv={0};
        int lv;
        sc_need_slice_rt=TRUE;
        sc_need_async_rt=TRUE;
        lv=hier14(&vv);
        needtoken(')');
        if (lv)
          rvalue(&vv);
        if (!vv.is_string && (vv.ident==iARRAY || vv.ident==iREFARRAY)) {
          pushreg(sPRI);
          call_slice_rt("__str_from_cstr",1);
        }
        pushreg(sPRI);
        call_slice_rt("__vm_task_resolved",1);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->strict_type=stTASK;
        lval->is_task=TRUE;
        lval->task_inner_stype=(!vv.is_string && (vv.ident==iARRAY || vv.ident==iREFARRAY)) ? stSTRING : vv.strict_type;
        lval->task_inner_class_id=vv.class_id;
        lval->task_inner_is_string=(char)(vv.is_string || vv.ident==iARRAY || vv.ident==iREFARRAY);
        lval->task_inner_tag=vv.tag;
        pc_sideeffect=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"task_resolve")==0 && matchtoken('(')) {
        value vt={0}, vv={0};
        int lvt, lvv;
        sc_need_slice_rt=TRUE;
        sc_need_async_rt=TRUE;
        lvt=hier14(&vt);
        if (lvt)
          rvalue(&vt);
        pushreg(sPRI);
        needtoken(',');
        lvv=hier14(&vv);
        needtoken(')');
        if (lvv)
          rvalue(&vv);
        if (!vv.is_string && (vv.ident==iARRAY || vv.ident==iREFARRAY)) {
          pushreg(sPRI);
          call_slice_rt("__str_from_cstr",1);
        }
        popreg(sALT);
        pushreg(sPRI);
        pushreg(sALT);
        call_slice_rt("__vm_task_resolve",2);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->tag=pc_addtag("bool");
        lval->strict_type=stBOOL;
        pc_sideeffect=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"task_reject")==0 && matchtoken('(')) {
        value vt={0}, vm={0};
        int lvt, lvm;
        sc_need_slice_rt=TRUE;
        sc_need_async_rt=TRUE;
        lvt=hier14(&vt);
        if (lvt)
          rvalue(&vt);
        pushreg(sPRI);
        needtoken(',');
        lvm=hier14(&vm);
        needtoken(')');
        if (lvm)
          rvalue(&vm);
        if (!vm.is_string && (vm.ident==iARRAY || vm.ident==iREFARRAY)) {
          pushreg(sPRI);
          call_slice_rt("__str_from_cstr",1);
        }
        popreg(sALT);
        pushreg(sPRI);
        pushreg(sALT);
        call_slice_rt("__vm_task_reject",2);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->tag=pc_addtag("bool");
        lval->strict_type=stBOOL;
        pc_sideeffect=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"task_is_done")==0 && matchtoken('(')) {
        value vt={0};
        sc_need_slice_rt=TRUE;
        sc_need_async_rt=TRUE;
        if (hier14(&vt))
          rvalue(&vt);
        needtoken(')');
        pushreg(sPRI);
        call_slice_rt("__vm_task_is_done",1);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->tag=pc_addtag("bool");
        lval->strict_type=stBOOL;
        return FALSE;
      } /* if */
      if (strcmp(st,"task_is_ok")==0 && matchtoken('(')) {
        value vt={0};
        sc_need_slice_rt=TRUE;
        sc_need_async_rt=TRUE;
        if (hier14(&vt))
          rvalue(&vt);
        needtoken(')');
        pushreg(sPRI);
        call_slice_rt("__vm_task_is_ok",1);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->tag=pc_addtag("bool");
        lval->strict_type=stBOOL;
        return FALSE;
      } /* if */
      if (strcmp(st,"task_error")==0 && matchtoken('(')) {
        value vt={0};
        sc_need_slice_rt=TRUE;
        sc_need_async_rt=TRUE;
        if (hier14(&vt))
          rvalue(&vt);
        needtoken(')');
        pushreg(sPRI);
        call_slice_rt("__vm_task_error",1);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->tag=0;
        lval->is_string=TRUE;
        lval->strict_type=stSTRING;
        return FALSE;
      } /* if */
      if (strcmp(st,"json_stringify")==0 && matchtoken('(')) {
        value vj={0};
        sc_need_slice_rt=TRUE;
        sc_need_json_rt=TRUE;
        if (hier14(&vj))
          rvalue(&vj);
        needtoken(')');
        emit_json_wrap(&vj);
        pushreg(sPRI);
        call_slice_rt("__json_stringify",1);
        lval->ident=iEXPRESSION;
        lval->tag=0;
        lval->is_string=TRUE;
        lval->strict_type=stSTRING;
        return FALSE;
      } /* if */
      if (strcmp(st,"json_parse")==0 && matchtoken('(')) {
        value vs={0};
        sc_need_slice_rt=TRUE;
        sc_need_json_rt=TRUE;
        if (hier14(&vs))
          rvalue(&vs);
        needtoken(')');
        pushreg(sPRI);
        call_slice_rt(vs.is_string ? "__json_parse" : "__json_parse_cstr",1);
        lval->ident=iEXPRESSION;
        lval->tag=0;
        lval->strict_type=stJSON;
        return FALSE;
      } /* if */
      if (strcmp(st,"json_push")==0 && matchtoken('(')) {
        value varr={0}, velem={0};
        sc_need_slice_rt=TRUE;
        sc_need_json_rt=TRUE;
        if (hier14(&varr))
          rvalue(&varr);
        pushreg(sPRI);
        needtoken(',');
        if (hier14(&velem))
          rvalue(&velem);
        needtoken(')');
        emit_json_wrap(&velem);
        pushreg(sPRI);
        call_slice_rt("__json_arr_push",2);
        lval->ident=iEXPRESSION;
        lval->tag=0;
        lval->strict_type=stJSON;
        pc_sideeffect=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"json_type")==0 && matchtoken('(')) {
        value vj={0};
        sc_need_slice_rt=TRUE;
        sc_need_json_rt=TRUE;
        if (hier14(&vj))
          rvalue(&vj);
        needtoken(')');
        pushreg(sPRI);
        call_slice_rt("__json_type",1);
        lval->ident=iEXPRESSION;
        lval->tag=0;
        lval->strict_type=stINT;
        return FALSE;
      } /* if */
      if (strcmp(st,"len")==0 && matchtoken('(')) {
        value vs;
        int is_lv=hier14(&vs);
        needtoken(')');
        if (vs.strict_type==stJSON) {
          sc_need_slice_rt=TRUE;
          sc_need_json_rt=TRUE;
          if (is_lv)
            rvalue(&vs);
          pushreg(sPRI);
          call_slice_rt("__json_len",1);
          lval->ident=iEXPRESSION;
          lval->tag=0;
          lval->strict_type=stINT;
          return FALSE;
        } else if (vs.is_slice || vs.is_string) {
          sc_need_slice_rt=TRUE;
          if (is_lv)
            rvalue(&vs);
          pushreg(sPRI);
          call_slice_rt("__slice_len",1);
          lval->ident=iEXPRESSION;
          lval->tag=0;
          lval->is_slice=FALSE;
          return FALSE;
        } else if (vs.sym!=NULL && vs.sym->ident==iARRAY && vs.sym->dim.array.length>0) {
          ldconst(vs.sym->dim.array.length,sPRI);
          lval->ident=iCONSTEXPR;
          lval->constval=vs.sym->dim.array.length;
          lval->tag=0;
          return FALSE;
        } else {
          sc_need_slice_rt=TRUE;
          if (is_lv)
            rvalue(&vs);
          pushreg(sPRI);
          call_slice_rt("__slice_len",1);
          lval->ident=iEXPRESSION;
          lval->tag=0;
          lval->is_slice=FALSE;
          return FALSE;
        } /* if */
      } /* if */
      if (strcmp(st,"cap")==0 && matchtoken('(')) {
        value vs;
        sc_need_slice_rt=TRUE;
        if (hier14(&vs))
          rvalue(&vs);
        needtoken(')');
        pushreg(sPRI);
        call_slice_rt("__slice_cap",1);
        lval->ident=iEXPRESSION;
        lval->tag=0;
        lval->is_slice=FALSE;
        return FALSE;
      } /* if */
      if (strcmp(st,"copy")==0 && matchtoken('(')) {
        value vdst,vsrc;
        sc_need_slice_rt=TRUE;
        if (hier14(&vdst))
          rvalue(&vdst);
        pushreg(sPRI);
        needtoken(',');
        if (hier14(&vsrc))
          rvalue(&vsrc);
        pushreg(sPRI);
        needtoken(')');
        call_slice_rt("__slice_copy",2);
        lval->ident=iEXPRESSION;
        lval->tag=0;
        lval->is_slice=FALSE;
        return FALSE;
      } /* if */
      if (strcmp(st,"reserve")==0 && matchtoken('(')) {
        value vs,vcap;
        sc_need_slice_rt=TRUE;
        if (hier14(&vs))
          rvalue(&vs);
        pushreg(sPRI);
        needtoken(',');
        if (hier14(&vcap))
          rvalue(&vcap);
        pushreg(sPRI);
        needtoken(')');
        call_slice_rt("__slice_reserve",2);
        lval->ident=iEXPRESSION;
        lval->tag=vs.tag;
        lval->is_slice=TRUE;
        return FALSE;
      } /* if */
      if (strcmp(st,"shrink_to_fit")==0 && matchtoken('(')) {
        value vs;
        sc_need_slice_rt=TRUE;
        if (hier14(&vs))
          rvalue(&vs);
        needtoken(')');
        pushreg(sPRI);
        call_slice_rt("__slice_shrink",1);
        lval->ident=iEXPRESSION;
        lval->tag=vs.tag;
        lval->is_slice=TRUE;
        return FALSE;
      } /* if */
      if (!sc_allowproccall)
        return error_suggest(17,st,NULL,estSYMBOL,esfVARCONST); /* undefined symbol */
      /* an unknown symbol, but used in a way compatible with the "procedure
       * call" syntax. So assume that the symbol refers to a function.
       */
      assert(sc_status==statFIRST);
      sym=fetchfunc(st,0);
      if (sym==NULL)
        error(103);     /* insufficient memory */
    } /* if */
    assert(sym!=NULL);
    assert(sym->ident==iFUNCTN || sym->ident==iREFFUNC);
    lval->sym=sym;
    lval->ident=sym->ident;
    lval->tag=sym->tag;
    return FALSE;       /* return 0 for function (not an lvalue) */
  } /* if */
  if (tok=='&') {
    /* Mutable borrow expression: &mut var */
    cell v2;
    char *s2;
    int t2=lex(&v2,&s2);
    if (t2==tSYMBOL && strcmp(s2,"mut")==0 && needtoken(tSYMBOL)) {
      symbol *bsym;
      tokeninfo(&v2,&s2);
      bsym=findloc(s2);
      if (bsym==NULL)
        bsym=findglb(s2,sSTATEVAR);
      if (bsym==NULL) {
        error(17,s2);
        return FALSE;
      }
      {
        value tv={0};
        tv.sym=bsym;
        tv.ident=bsym->ident;
        if (bsym->ident==iVARIABLE || bsym->ident==iREFERENCE)
          rvalue(&tv);
      }
      clear_value(lval);
      lval->ident=iEXPRESSION;
      lval->sym=bsym;
      lval->tag=bsym->tag;
      lval->is_slice=(char)((bsym->flags & flagSLICE)!=0);
      lval->is_string=(char)((bsym->flags & flagSTRING)!=0);
      lval->strict_type=bsym->strict_type;
      lval->class_id=bsym->class_id;
      lval->own_expr=oexBORROW_MUT;
      lval->own_sym=bsym;
      markusage(bsym,uREAD);
      return FALSE;
    }
    error(29);
    return FALSE;
  } /* if (tok=='&') */
  if (tok==tNEW) {
    /* OOP instantiation: new ClassName(args...) */
    class_info_t *cls;
    int fi;
    if (!needtoken(tSYMBOL))
      return FALSE;
    tokeninfo(&val,&st);
    cls=oop_find_class(st);
    if (cls==NULL) {
      error(17,st);
      return FALSE;
    }
    if (cls->is_interface) {
      error(29);
      if (matchtoken('(')) {
        while (freading && !matchtoken(')'))
          lex(&val,&st);
      }
      lval->strict_type=stCLASS;
      lval->class_id=cls->id;
      return FALSE;
    }
    sc_need_slice_rt=TRUE;
    /* __oop_alloc(cells, class_id) -> push class_id, then cells */
    ldconst((cell)cls->id,sPRI);
    pushreg(sPRI);
    ldconst((cell)(1+cls->num_fields),sPRI);
    pushreg(sPRI);
    call_slice_rt("__oop_alloc",2); /* obj handle in PRI */
    /* Initialize fields that have default values */
    for (fi=0; fi<cls->num_fields; fi++) {
      class_field_t *f=&cls->fields[fi];
      if (f->has_default==1) {
        pushreg(sPRI);          /* obj (3rd arg of __oop_set) */
        ldconst((cell)f->offset,sPRI);
        pushreg(sPRI);          /* offset (2nd arg) */
        ldconst(f->def_val,sPRI);
        pushreg(sPRI);          /* val (1st arg) */
        call_slice_rt("__oop_set",3); /* returns obj in PRI */
      } else if (f->has_default==2 && f->def_str!=NULL) {
        int sidx=litidx;
        const char *p=f->def_str;
        cell saddr;
        while (*p)
          litadd((cell)(unsigned char)*p++);
        litadd(0);
        saddr=(sidx+glb_declared)*(cell)sizeof(cell);
        pushreg(sPRI);          /* obj */
        ldconst((cell)f->offset,sPRI);
        pushreg(sPRI);          /* offset */
        ldconst(saddr,sPRI);
        pushreg(sPRI);
        call_slice_rt("__str_from_cstr",1);
        pushreg(sPRI);          /* val */
        call_slice_rt("__oop_set",3); /* returns obj in PRI */
      }
    }
    /* Call constructor if present */
    if (matchtoken('(')) {
      if (cls->has_constructor) {
        symbol *csym=findglb(cls->ctor_mangled,sGLOBAL);
        if (csym!=NULL) {
          pushreg(sPRI);
          call_slice_rt("__oop_push_this",1); /* save obj for return */
          pushreg(sPRI);
          call_slice_rt("__oop_push_this",1); /* pass obj as 'this' to ctor */
          sc_method_has_this=TRUE;
          callfunction(csym,lval,TRUE);
          call_slice_rt("__oop_pop_this",0);  /* restore obj into PRI */
        } else {
          needtoken(')');
        }
      } else {
        needtoken(')');
      }
    }
    clear_value(lval);
    lval->ident=iEXPRESSION;
    lval->strict_type=stCLASS;
    lval->class_id=cls->id;
    lval->exact_class_id=cls->id;
    lval->own_expr=oexFRESH;
    return FALSE;
  } /* if (tok==tNEW) */
  if (tok=='[') {
    if (matchtoken(']')) {
      if (matchtoken('{')) {
        /* Go-style slice literal []{ ... } */
        int count=0;
        sc_need_slice_rt=TRUE;
        if (matchtoken('}')) {
          ldconst(0,sPRI);
        } else {
          do {
            value velem;
            if (hier14(&velem))
              rvalue(&velem);
            pushreg(sPRI);
            count++;
          } while (matchtoken(','));
          needtoken('}');
          ldconst(count,sPRI);
          pushreg(sPRI);
          call_slice_rt("__slice_lit_rev",count+1);
        } /* if */
        lval->ident=iEXPRESSION;
        lval->tag=0;
        lval->is_slice=TRUE;
        return FALSE;
      } else {
        /* Empty JSON array literal [] */
        sc_need_slice_rt=TRUE;
        sc_need_json_rt=TRUE;
        call_slice_rt("__json_arr_new",0);
        clear_value(lval);
        lval->ident=iEXPRESSION;
        lval->strict_type=stJSON;
        return FALSE;
      } /* if */
    } else {
      /* Non-empty JSON array literal [ elem1, elem2, ... ] */
      sc_need_slice_rt=TRUE;
      sc_need_json_rt=TRUE;
      call_slice_rt("__json_arr_new",0);
      do {
        if (matchtoken(']')) {
          lexpush();
          break;
        }
        pushreg(sPRI);          /* push arr handle */
        {
          value velem={0};
          if (hier14(&velem))
            rvalue(&velem);
          emit_json_wrap(&velem);
          pushreg(sPRI);        /* push val node */
        }
        call_slice_rt("__json_arr_push",2);
      } while (matchtoken(','));
      needtoken(']');
      clear_value(lval);
      lval->ident=iEXPRESSION;
      lval->strict_type=stJSON;
      return FALSE;
    } /* if */
  } /* if */
  if (tok=='{') {
    cell v2;
    char *s2;
    int t2=lex(&v2,&s2);
    if (t2=='}' || t2==tLABEL || t2==tSTRING) {
      /* JSON object literal { ... } */
      sc_need_slice_rt=TRUE;
      sc_need_json_rt=TRUE;
      call_slice_rt("__json_obj_new",0);
      if (t2!='}') {
        int first_pair=TRUE;
        do {
          cell kval, key_lit_addr=0;
          char *kstr;
          int ktok;
          if (first_pair) {
            ktok=t2;
            kval=v2;
            kstr=s2;
            first_pair=FALSE;
          } else {
            if (matchtoken('}')) {
              lexpush();
              break;
            }
            ktok=lex(&kval,&kstr);
          }
          pushreg(sPRI);        /* push obj handle */
          if (ktok==tSTRING) {
            key_lit_addr=(kval+glb_declared)*(cell)sizeof(cell);
            needtoken(':');
          } else if (ktok==tLABEL) {
            int kidx=litidx;
            const char *p=kstr;
            while (*p)
              litadd((cell)(unsigned char)*p++);
            litadd(0);
            key_lit_addr=(kidx+glb_declared)*(cell)sizeof(cell);
          } else if (ktok==tSYMBOL) {
            int kidx=litidx;
            const char *p=kstr;
            while (*p)
              litadd((cell)(unsigned char)*p++);
            litadd(0);
            key_lit_addr=(kidx+glb_declared)*(cell)sizeof(cell);
            needtoken(':');
          } else {
            error(29);
          }
          ldconst(key_lit_addr,sPRI);
          pushreg(sPRI);        /* push key cstr */
          {
            value vval={0};
            if (hier14(&vval))
              rvalue(&vval);
            emit_json_wrap(&vval);
            pushreg(sPRI);      /* push val node */
          }
          call_slice_rt("__json_obj_set_cstr",3);
        } while (matchtoken(','));
        needtoken('}');
      } /* if */
      clear_value(lval);
      lval->ident=iEXPRESSION;
      lval->strict_type=stJSON;
      return FALSE;
    } else {
      /* Classic Pawn constant array literal { 1, 2, 3 } */
      int tag,lasttag=-1,index,ident;
      cell item,cidx,startlit=litidx;
      lexpush();
      do {
        assert(staging);
        stgget(&index,&cidx);
        ident=expression(&item,&tag,NULL,FALSE);
        stgdel(index,cidx);
        if (ident!=iCONSTEXPR)
          error(8);
        if (lasttag<0)
          lasttag=tag;
        else
          check_tagmismatch(lasttag,tag,FALSE,-1);
        litadd(item);
      } while (matchtoken(','));
      if (!needtoken('}'))
        lexclr(FALSE);
      ldconst((startlit+glb_declared)*(cell)sizeof(cell),sPRI);
      lval->ident=iARRAY;
      lval->constval=litidx-startlit;
      return FALSE;
    } /* if */
  } /* if */
  lexpush();            /* push the token, it is analyzed by constant() */
  if (constant(lval)==0) {
    error(29);          /* expression error, assumed 0 */
    ldconst(0,sPRI);    /* load 0 */
  } /* if */
  return FALSE;         /* return 0 for constants (or errors) */
}

static void clear_value(value *lval)
{
  lval->sym=NULL;
  lval->constval=0L;
  lval->tag=0;
  lval->ident=0;
  lval->boolresult=FALSE;
  lval->is_slice=FALSE;
  lval->is_string=FALSE;
  lval->strict_type=stNONE;
  lval->is_json_elem=FALSE;
  lval->is_file_read=FALSE;
  lval->class_id=0;
  lval->exact_class_id=0;
  lval->is_task=FALSE;
  lval->task_inner_stype=stNONE;
  lval->task_inner_class_id=0;
  lval->task_inner_is_string=FALSE;
  lval->task_inner_tag=0;
  lval->own_expr=oexNONE;
  lval->own_sym=NULL;
  /* do not clear lval->arrayidx, it is preset in hier14() */
  /* do not clear lval->cmptag */
}

static void setdefarray(cell *string,cell size,cell array_sz,cell *dataaddr,int fconst)
{
  /* The routine must copy the default array data onto the heap, as to avoid
   * that a function can change the default value. An optimization is that
   * the default array data is "dumped" into the data segment only once (on the
   * first use).
   */
  assert(string!=NULL);
  assert(size>0);
  /* check whether to dump the default array */
  assert(dataaddr!=NULL);
  if (sc_status==statWRITE && *dataaddr<0) {
    int i;
    *dataaddr=(litidx+glb_declared)*sizeof(cell);
    for (i=0; i<size; i++)
      litadd(*string++);
  } /* if */

  /* if the function is known not to modify the array (meaning that it also
   * does not modify the default value), directly pass the address of the
   * array in the data segment.
   */
  if (fconst) {
    ldconst(*dataaddr,sPRI);
  } else {
    /* Generate the code:
     *  CONST.pri dataaddr                ;address of the default array data
     *  HEAP      array_sz*sizeof(cell)   ;heap address in ALT
     *  MOVS      size*sizeof(cell)       ;copy data from PRI to ALT
     *  MOVE.PRI                          ;PRI = address on the heap
     */
    ldconst(*dataaddr,sPRI);
    /* "array_sz" is the size of the argument (the value between the brackets
     * in the declaration), "size" is the size of the default array data.
     */
    assert(array_sz>=size);
    modheap((int)array_sz*sizeof(cell));
    /* the amount of data stored on the heap is kept in a local variable in
     * callfunction(); it is therefore not necessary to adjust decl_heap
     */
    /* ??? should perhaps fill with zeros first */
    memcopy(size*sizeof(cell));
    moveto1();
  } /* if */
}

static int findnamedarg(arginfo *arg,char *name)
{
  int i;

  for (i=0; arg[i].ident!=0 && arg[i].ident!=iVARARGS; i++)
    if (strcmp(arg[i].name,name)==0)
      return i;
  return -1;
}

enum {
  ARG_UNHANDLED,
  ARG_IGNORED,
  ARG_DONE,
};

static int fmt_lit_get_byte(int lit_start, int is_packed, int idx)
{
  if (!is_packed)
    return (int)(litq[lit_start + idx] & 0xFF);
  {
    int ci = idx / (int)sizeof(cell);
    int bi = ((int)sizeof(cell) - 1) - (idx % (int)sizeof(cell));
    return (int)(((ucell)litq[lit_start + ci] >> (bi * 8)) & 0xFF);
  }
}

static void fmt_lit_set_byte(int lit_start, int is_packed, int idx, unsigned char ch)
{
  if (!is_packed) {
    litq[lit_start + idx] = (cell)ch;
  } else {
    int ci = idx / (int)sizeof(cell);
    int bi = ((int)sizeof(cell) - 1) - (idx % (int)sizeof(cell));
    ucell mask = ~((ucell)0xFF << (bi * 8));
    litq[lit_start + ci] = (cell)(((ucell)litq[lit_start + ci] & mask) | ((ucell)ch << (bi * 8)));
  }
}

/* Scan a format string literal in litq[], record specifier characters in specs[],
 * and rewrite any %[flags][width][.prec]j specifier in-place to 's' so standard
 * SA-MP / AMX printf() and format() natively print the stringified JSON.
 */
static int scan_and_rewrite_json_fmt(int lit_start, int lit_len, char *specs, int max_specs)
{
  int is_packed, max_chars, i = 0, count = 0;
  if (lit_start < 0 || lit_len <= 0 || lit_start + lit_len > litidx)
    return 0;
  is_packed = ((ucell)litq[lit_start] > UCHAR_MAX);
  max_chars = is_packed ? (lit_len * (int)sizeof(cell)) : lit_len;
  while (i < max_chars) {
    int ch = fmt_lit_get_byte(lit_start, is_packed, i);
    if (ch == 0)
      break;
    if (ch != '%') {
      i++;
      continue;
    }
    i++;
    if (i >= max_chars)
      break;
    ch = fmt_lit_get_byte(lit_start, is_packed, i);
    if (ch == 0)
      break;
    if (ch == '%') {
      i++;
      continue;
    }
    while (i < max_chars && (ch == '-' || ch == '+' || ch == ' ' || ch == '#' || ch == '0')) {
      i++;
      ch = (i < max_chars) ? fmt_lit_get_byte(lit_start, is_packed, i) : 0;
    }
    if (ch == '*') {
      if (count < max_specs)
        specs[count++] = '*';
      i++;
      ch = (i < max_chars) ? fmt_lit_get_byte(lit_start, is_packed, i) : 0;
    } else {
      while (i < max_chars && ch >= '0' && ch <= '9') {
        i++;
        ch = (i < max_chars) ? fmt_lit_get_byte(lit_start, is_packed, i) : 0;
      }
    }
    if (ch == '.') {
      i++;
      ch = (i < max_chars) ? fmt_lit_get_byte(lit_start, is_packed, i) : 0;
      if (ch == '*') {
        if (count < max_specs)
          specs[count++] = '*';
        i++;
        ch = (i < max_chars) ? fmt_lit_get_byte(lit_start, is_packed, i) : 0;
      } else {
        while (i < max_chars && ch >= '0' && ch <= '9') {
          i++;
          ch = (i < max_chars) ? fmt_lit_get_byte(lit_start, is_packed, i) : 0;
        }
      }
    }
    if (ch == 0)
      break;
    if (ch == 'j')
      fmt_lit_set_byte(lit_start, is_packed, i, 's');
    if (count < max_specs)
      specs[count++] = (char)ch;
    i++;
  }
  return count;
}

/* Scan a SA-MP CallLocalFunction/CallRemoteFunction/SetTimerEx specifier string
 * literal (unprefixed characters like "isj", "dj", "aij") in litq[], record
 * specifier characters in specs[], and rewrite 'j' in-place to repl_char
 * ('i' for same-AMX live JSON handles, 's' for cross-AMX serialized JSON).
 */
static int scan_and_rewrite_call_fmt(int lit_start, int lit_len, char *specs, int max_specs, unsigned char repl_char)
{
  int is_packed, max_chars, i = 0, count = 0;
  if (lit_start < 0 || lit_len <= 0 || lit_start + lit_len > litidx)
    return 0;
  is_packed = ((ucell)litq[lit_start] > UCHAR_MAX);
  max_chars = is_packed ? (lit_len * (int)sizeof(cell)) : lit_len;
  while (i < max_chars) {
    int ch = fmt_lit_get_byte(lit_start, is_packed, i);
    if (ch == 0)
      break;
    if (ch == 'j')
      fmt_lit_set_byte(lit_start, is_packed, i, repl_char);
    if (count < max_specs)
      specs[count++] = (char)ch;
    i++;
  }
  return count;
}

/*  callfunction
 *
 *  Generates code to call a function. This routine handles default arguments
 *  and positional as well as named parameters.
 */
static void callfunction(symbol *sym,value *lval_result,int matchparanthesis)
{
static long nest_stkusage=0L;
static int nesting=0;
  int locheap;
  int close,lvalue;
  int argpos;       /* index in the output stream (argpos==nargs if positional parameters) */
  int argidx=0;     /* index in "arginfo" list */
  int nargs=0;      /* number of arguments */
  int heapalloc=0;
  int namedparams=FALSE;
  int has_varargs=FALSE;
  int is_local_call_fmt=(strcmp(sym->name,"CallLocalFunction")==0 ||
                         strcmp(sym->name,"SetTimerEx")==0);
  int is_remote_call_fmt=(strcmp(sym->name,"CallRemoteFunction")==0);
  char fmt_specs[64];
  int fmt_spec_count=0;
  int vararg_idx=0;
  value lval = {0};
  arginfo *arg;
  char arglist[sMAXARGS];
  constvalue_root arrayszlst = { NULL, NULL};/* array size list starts empty */
  constvalue_root taglst = { NULL, NULL};    /* tag list starts empty */
  symbol *symret;
  cell lexval;
  char *lexstr;

  assert(sym!=NULL);
  lval_result->ident=iEXPRESSION; /* preset, may be changed later */
  lval_result->constval=0;
  lval_result->tag=sym->tag;
  /* check whether we are inside a function */
  if (curfunc==NULL) {
    /* functions cannot be called at global scope */
    error(29); /* invalid expression, assumed zero */
    return;
  }
  /* check whether this is a function that returns an array */
  symret=finddepend(sym->mangled_sym ? sym->mangled_sym : sym);
  assert(symret==NULL || symret->ident==iREFARRAY);
  if (symret!=NULL) {
    int retsize;
    /* allocate space on the heap for the array, and pass the pointer to the
     * reserved memory block as a hidden parameter
     */
    retsize=(int)array_totalsize(symret);
    if (retsize<=0) {
      error(92,sym->name);
    } /* if */
    modheap(retsize*sizeof(cell));/* address is in ALT */
    pushreg(sALT);                /* pass ALT as the last (hidden) parameter */
    decl_heap+=retsize;
    /* also mark the ident of the result as "array" */
    lval_result->ident=iREFARRAY;
    lval_result->sym=symret;
  } else {
    if ((sym->flags & flagASYNC)!=0) {
      lval_result->is_slice=FALSE;
      lval_result->is_string=FALSE;
      lval_result->strict_type=stTASK;
      lval_result->class_id=0;
      lval_result->tag=0;
      lval_result->is_task=TRUE;
      lval_result->task_inner_stype=sym->strict_type;
      lval_result->task_inner_class_id=sym->class_id;
      lval_result->task_inner_is_string=(char)((sym->flags & flagSTRING)!=0);
      lval_result->task_inner_tag=sym->tag;
    } else {
      lval_result->is_slice=(char)((sym->flags & flagSLICE)!=0);
      lval_result->is_string=(char)((sym->flags & flagSTRING)!=0);
      lval_result->strict_type=sym->strict_type;
      lval_result->class_id=sym->class_id;
    }
    if (sym->own_ret==owOWNED) {
      lval_result->own_expr=oexFRESH;
      lval_result->own_sym=NULL;
    } else {
      lval_result->own_expr=oexNONE;
      lval_result->own_sym=NULL;
    }
  } /* if */
  locheap=decl_heap;

  nesting++;
  assert(nest_stkusage>=0);
  #if !defined NDEBUG
    if (nesting==1)
      assert(nest_stkusage==0);
  #endif
  sc_allowproccall=FALSE;       /* parameters may not use procedure call syntax */

  if ((sym->flags & flagDEPRECATED)!=0) {
    char *ptr= (sym->documentation!=NULL) ? sym->documentation : "";
    error(234,sym->name,ptr);   /* deprecated (probably a native function) */
  } /* if */

  /* run through the arguments */
  arg=sym->dim.arglist;
  assert(arg!=NULL);
  {
    int va_i;
    for (va_i=0; arg[va_i].ident!=0; va_i++) {
      if (arg[va_i].ident==iVARARGS) {
        has_varargs=TRUE;
        break;
      }
    }
  }
  if (sym->is_inline_func) {
    capture_item_t *item;
    capture_item_t *cap_list = sym->mangled_sym ? sym->mangled_sym->capture_list : sym->capture_list;
    symbol *cap_arr[sMAXARGS];
    int num_caps = 0;
    int i;

    for (item = cap_list; item != NULL; item = item->next) {
      if (num_caps < sMAXARGS)
        cap_arr[num_caps++] = item->parent_sym;
    }
    for (i = num_caps - 1; i >= 0; i--) {
      symbol *cap = cap_arr[i];
      symbol *caller_var = findloc(cap->name);
      if (caller_var == NULL)
        caller_var = cap;
      address(caller_var, sPRI);
      pushreg(sPRI);
      nest_stkusage++;
    }
  }
  int has_this=FALSE;
  class_info_t *vdisp_cls=sc_vdisp_cls;
  const char *vdisp_method=sc_vdisp_method;
  sc_vdisp_cls=NULL;
  sc_vdisp_method=NULL;
  stgmark(sSTARTREORDER);
  memset(arglist,ARG_UNHANDLED,sizeof arglist);
  if (sc_method_has_this) {
    has_this=TRUE;
    sc_method_has_this=FALSE;
    stgmark((char)(sEXPRSTART+0)); /* mark the hidden 'this' argument */
    arglist[0]=ARG_DONE;
    argidx=1;
    nargs=1;
  }
  if (matchparanthesis) {
    /* Opening brace was already parsed, if closing brace follows, this
     * call passes no parameters.
     */
    close=matchtoken(')');
  } else {
    /* When we find an end of line here, it may be a function call passing
     * no parameters, or it may be that the first parameter is on a line
     * below. But as a parameter can be anything, this is difficult to check.
     * The only simple check that we have is the use of "named parameters".
     */
    close=matchtoken(tTERM);
    if (close) {
      close=!matchtoken('.');
      if (!close)
        lexpush();                /* reset the '.' */
    } /* if */
  } /* if */
  if (!close) {
    do {
      if (matchtoken('.')) {
        namedparams=TRUE;
        if (needtoken(tSYMBOL))
          tokeninfo(&lexval,&lexstr);
        else
          lexstr="";
        argpos=findnamedarg(arg,lexstr);
        if (argpos<0) {
          error(17,lexstr);       /* undefined symbol */
          break;                  /* exit loop, argpos is invalid */
        } /* if */
        needtoken('=');
        argidx=argpos;
      } else {
        if (namedparams)
          error(44);   /* positional parameters must precede named parameters */
        argpos=nargs;
      } /* if */
      /* the number of arguments this was already checked at the declaration
       * of the function; check it again for functions with a variable
       * argument list
       */
      if (argpos>=sMAXARGS) {
        error(45);                /* too many function arguments */
        break;
      } /* if */
      stgmark((char)(sEXPRSTART+argpos));/* mark beginning of new expression in stage */
      if (arglist[argpos]!=ARG_UNHANDLED)
        error(58);                /* argument already set */
      if (matchtoken('_')) {
        arglist[argpos]=ARG_IGNORED;  /* flag argument as "present, but ignored" */
        if (arg[argidx].ident==0 || arg[argidx].ident==iVARARGS) {
          error(202);             /* argument count mismatch */
        } else if (!arg[argidx].hasdefault) {
          error(34,nargs+1);      /* argument has no default value */
        } /* if */
        if (arg[argidx].ident!=0 && arg[argidx].ident!=iVARARGS)
          argidx++;
        /* The rest of the code to handle default values is at the bottom
         * of this routine where default values for unspecified parameters
         * are (also) handled. Note that above, the argument is flagged as
         * ARG_IGNORED.
         */
      } else {
        arglist[argpos]=ARG_DONE; /* flag argument as "present" */
        if (arg[argidx].ident!=0 && arg[argidx].numtags==1)
          lval.cmptag=arg[argidx].tags[0];  /* set the expected tag, if any */
        lvalue=hier14(&lval);
        if (has_varargs && arg[argidx].ident==iREFARRAY && arg[argidx+1].ident==iVARARGS &&
            lval.ident==iARRAY && lval.sym==NULL && lval.constval<0 && !lval.is_string) {
          if (is_local_call_fmt) {
            fmt_spec_count=scan_and_rewrite_call_fmt(litidx+(int)lval.constval,(int)(-lval.constval),
                                                     fmt_specs,(int)sizeof(fmt_specs),'i');
          } else if (is_remote_call_fmt) {
            fmt_spec_count=scan_and_rewrite_call_fmt(litidx+(int)lval.constval,(int)(-lval.constval),
                                                     fmt_specs,(int)sizeof(fmt_specs),'s');
          } else {
            fmt_spec_count=scan_and_rewrite_json_fmt(litidx+(int)lval.constval,(int)(-lval.constval),
                                                     fmt_specs,(int)sizeof(fmt_specs));
          }
        }
        /* Mark the symbol as "read" so it won't be omitted from P-code.
         * Native functions are marked as read at the point of their call,
         * so we don't handle them here; see ffcall().
         */
        if (lval.sym!=NULL && (lval.sym->usage & uNATIVE)==0) {
          markusage(lval.sym,uREAD);
        } /* if */
        assert(sc_status==statFIRST || arg[argidx].ident==0 || arg[argidx].tags!=NULL);
        switch (arg[argidx].ident) {
        case 0:
          error(202);             /* argument count mismatch */
          break;
        case iVARARGS:
          /* always pass by reference */
          {
            char fmt_spec=(vararg_idx<fmt_spec_count) ? fmt_specs[vararg_idx] : 0;
            vararg_idx++;
            if (fmt_spec=='j' && is_local_call_fmt) {
              if (lval.own_sym!=NULL && lval.own_sym->own_mode!=owNONE)
                own_check_read(lval.own_sym);
              sc_need_slice_rt=TRUE;
              sc_need_json_rt=TRUE;
              if (lval.strict_type==stJSON && (lval.ident==iVARIABLE || lval.ident==iREFERENCE) && lvalue) {
                address(lval.sym,sPRI);
              } else {
                if (lvalue && lval.ident!=iARRAY && lval.ident!=iREFARRAY)
                  rvalue(&lval);
                emit_json_wrap(&lval);
                setheap_pri();
                heapalloc++;
                nest_stkusage++;
              }
            } else if (fmt_spec=='j') {
              if (lval.own_sym!=NULL && lval.own_sym->own_mode!=owNONE)
                own_check_read(lval.own_sym);
              sc_need_slice_rt=TRUE;
              sc_need_json_rt=TRUE;
              if (lvalue && lval.ident!=iARRAY && lval.ident!=iREFARRAY)
                rvalue(&lval);
              emit_json_wrap(&lval);
              pushreg(sPRI);
              call_slice_rt("__json_stringify",1);
              pushreg(sPRI);
              call_slice_rt("__str_cstr",1);
            } else if (lval.is_string) {
              sc_need_slice_rt=TRUE;
              if (lvalue)
                rvalue(&lval);
              pushreg(sPRI);
              call_slice_rt("__str_cstr",1);
            } else if (lval.strict_type==stJSON) {
              if (lval.own_sym!=NULL && lval.own_sym->own_mode!=owNONE)
                own_check_read(lval.own_sym);
              sc_need_slice_rt=TRUE;
              sc_need_json_rt=TRUE;
              if (lvalue)
                rvalue(&lval);
              if (fmt_spec=='d' || fmt_spec=='i' || fmt_spec=='x' || fmt_spec=='c' || fmt_spec=='b') {
                emit_json_unbox_sc3(stINT);
                setheap_pri();
                heapalloc++;
                nest_stkusage++;
              } else if (fmt_spec=='f') {
                emit_json_unbox_sc3(stFLOAT);
                setheap_pri();
                heapalloc++;
                nest_stkusage++;
              } else {
                pushreg(sPRI);
                call_slice_rt(lval.is_json_elem ? "__json_to_str" : "__json_stringify",1);
                pushreg(sPRI);
                call_slice_rt("__str_cstr",1);
              }
            } else if (lval.ident==iVARIABLE || lval.ident==iREFERENCE) {
            assert(lval.sym!=NULL);
            if ((lval.sym->usage & uCONST)!=0 && (arg[argidx].usage & uCONST)==0) {
              /* treat a "const" variable passed to a function with a non-const
               * "variable argument list" as a constant here */
              if (!lvalue) {
                error(22);        /* need lvalue */
              } else {
                rvalue(&lval);    /* get value in PRI */
                setheap_pri();    /* address of the value on the heap in PRI */
                heapalloc++;
                nest_stkusage++;
              } /* if */
            } else if (lvalue) {
              address(lval.sym,sPRI);
            } else {
              setheap_pri();      /* address of the value on the heap in PRI */
              heapalloc++;
              nest_stkusage++;
            } /* if */
          } else if (lval.ident==iCONSTEXPR || lval.ident==iEXPRESSION
                     || lval.ident==iARRAYCHAR)
          {
            /* fetch value if needed */
            if (lval.ident==iARRAYCHAR)
              rvalue(&lval);
            /* allocate a cell on the heap and store the
             * value (already in PRI) there */
            setheap_pri();        /* address of the value on the heap in PRI */
            heapalloc++;
            nest_stkusage++;
          } /* if */
          /* ??? handle const array passed by reference */
          /* otherwise, the address is already in PRI */
          if (lval.sym!=NULL)
            markusage(lval.sym,uWRITTEN);
          check_tagmismatch_multiple(arg[argidx].tags,arg[argidx].numtags,lval.tag,-1);
          if (lval.tag!=0)
            append_constval(&taglst,arg[argidx].name,lval.tag,0);
          }
          break;
        case iVARIABLE:
          if ((arg[argidx].is_string || arg[argidx].strict_type==stANY)
              && !lval.is_string
              && (lval.ident==iARRAY || lval.ident==iREFARRAY))
          {
            if (!(sym->name[0]=='_' && sym->name[1]=='_') || strchr(sym->name,'$')!=NULL) {
              sc_need_slice_rt=TRUE;
              pushreg(sPRI);
              call_slice_rt("__str_from_cstr",1);
            } /* else: internal runtime function expects raw cstr pointer in PRI */
          } else if (arg[argidx].strict_type>=stINT) {
            if (lval.ident==iLABEL || lval.ident==iFUNCTN || lval.ident==iREFFUNC)
              error(35,argidx+1); /* argument type mismatch */
            if (lvalue && lval.ident!=iARRAY && lval.ident!=iREFARRAY)
              rvalue(&lval);      /* get value (direct or indirect) */
            if (lval.is_file_read && arg[argidx].strict_type==stJSON) {
              sc_need_slice_rt=TRUE;
              sc_need_json_rt=TRUE;
              pushreg(sPRI);
              call_slice_rt("__file_parse_auto",1);
              lval.strict_type=stJSON;
              lval.is_string=FALSE;
              lval.own_expr=oexFRESH;
              lval.own_sym=NULL;
            } else if (lval.is_json_elem && arg[argidx].strict_type<=stSTRING)
              emit_json_unbox_sc3(arg[argidx].strict_type);
            else
              check_strict_type_ex(arg[argidx].strict_type,arg[argidx].class_id,lval.strict_type,lval.class_id,lval.tag,lval.ident,lval.is_string);
            if (arg[argidx].own_mode!=owNONE || lval.own_expr!=oexNONE)
              own_check_call_arg(&arg[argidx],lval.own_expr,lval.own_sym,lval.strict_type,(lval.is_string || lval.is_slice));
          } else {
            if (lval.ident==iLABEL || lval.ident==iFUNCTN || lval.ident==iREFFUNC
                || lval.ident==iARRAY || lval.ident==iREFARRAY)
              error(35,argidx+1); /* argument type mismatch */
            if (lvalue)
              rvalue(&lval);      /* get value (direct or indirect) */
          } /* if */
          /* otherwise, the expression result is already in PRI */
          assert(arg[argidx].numtags>0);
          if (arg[argidx].strict_type==stNONE) {
            check_userop(NULL,lval.tag,arg[argidx].tags[0],2,NULL,&lval.tag);
            check_tagmismatch_multiple(arg[argidx].tags,arg[argidx].numtags,lval.tag,-1);
          }
          if (lval.tag!=0)
            append_constval(&taglst,arg[argidx].name,lval.tag,0);
          argidx++;               /* argument done */
          break;
        case iREFERENCE:
          if (!lvalue || lval.ident==iARRAYCHAR)
            error(35,argidx+1);   /* argument type mismatch */
          if (lval.sym!=NULL && (lval.sym->usage & uCONST)!=0 && (arg[argidx].usage & uCONST)==0)
            error(35,argidx+1);   /* argument type mismatch */
          if (lval.ident==iVARIABLE || lval.ident==iREFERENCE) {
            if (lvalue) {
              assert(lval.sym!=NULL);
              address(lval.sym,sPRI);
            } else {
              setheap_pri();      /* address of the value on the heap in PRI */
              heapalloc++;
              nest_stkusage++;
            } /* if */
          } /* if */
          /* otherwise, the address is already in PRI */
          check_tagmismatch_multiple(arg[argidx].tags,arg[argidx].numtags,lval.tag,-1);
          if (lval.tag!=0)
            append_constval(&taglst,arg[argidx].name,lval.tag,0);
          argidx++;               /* argument done */
          if (lval.sym!=NULL)
            markusage(lval.sym,uWRITTEN);
          break;
        case iREFARRAY:
          if (lval.is_string) {
            sc_need_slice_rt=TRUE;
            if (lvalue)
              rvalue(&lval);
            pushreg(sPRI);
            call_slice_rt("__str_cstr",1);
            argidx++;
            break;
          } /* if */
          if (lval.strict_type==stJSON) {
            sc_need_slice_rt=TRUE;
            sc_need_json_rt=TRUE;
            if (lvalue)
              rvalue(&lval);
            pushreg(sPRI);
            call_slice_rt(lval.is_json_elem ? "__json_to_str" : "__json_stringify",1);
            pushreg(sPRI);
            call_slice_rt("__str_cstr",1);
            argidx++;
            break;
          } /* if */
          if (lval.ident!=iARRAY && lval.ident!=iREFARRAY
              && lval.ident!=iARRAYCELL)
          {
            error(35,argidx+1);   /* argument type mismatch */
            break;
          } /* if */
          if (lval.sym!=NULL && (lval.sym->usage & uCONST)!=0 && (arg[argidx].usage & uCONST)==0)
            error(35,argidx+1); /* argument type mismatch */
          /* Verify that the dimensions match with those in arg[argidx].
           * A literal array always has a single dimension.
           * An iARRAYCELL parameter is also assumed to have a single dimension.
           */
          if (lval.sym==NULL || lval.ident==iARRAYCELL) {
            if (arg[argidx].numdim!=1) {
              error(48);        /* array dimensions must match */
            } else {
              if (lval.sym==NULL && (arg[argidx].usage & uCONST)==0)
                    error(239);
              if (arg[argidx].dim[0]!=0) {
                assert(arg[argidx].dim[0]>0);
                if (lval.ident==iARRAYCELL) {
                  error(7);        /* array sizes must match */
                } else {
                  assert(lval.constval!=0); /* literal array must have a size */
                  /* A literal array must have exactly the same size as the
                   * function argument; a literal string may be smaller than
                   * the function argument.
                   */
                  if ((lval.constval>0 && arg[argidx].dim[0]!=lval.constval)
                    || (lval.constval<0 && arg[argidx].dim[0]<-lval.constval))
                    error(47);      /* array sizes must match */
                } /* if */
              } /* if */
            } /* if */
            if (lval.ident!=iARRAYCELL || lval.constval > 0) {
              /* save array size, for default values with uSIZEOF flag */
              cell array_sz=lval.constval;
              assert(array_sz!=0);/* literal array must have a size */
              if (array_sz<0)
                array_sz= -array_sz;
              append_constval(&arrayszlst,arg[argidx].name,array_sz,0);
            } /* if */
          } else {
            symbol *sym=lval.sym;
            short level=0;
            assert(sym!=NULL);
            if (sym->dim.array.level+1!=arg[argidx].numdim)
              error(48);          /* array dimensions must match */
            /* the lengths for all dimensions must match, unless the dimension
             * length was defined at zero (which means "undefined")
             */
            while (sym->dim.array.level>0) {
              assert(level<sDIMEN_MAX);
              if (arg[argidx].dim[level]!=0 && sym->dim.array.length!=arg[argidx].dim[level])
                error(47);        /* array sizes must match */
              else
                check_index_tagmismatch(sym->name,arg[argidx].idxtag[level],sym->x.tags.index,TRUE,0);
              append_constval(&arrayszlst,arg[argidx].name,sym->dim.array.length,level);
              sym=finddepend(sym);
              assert(sym!=NULL);
              level++;
            } /* if */
            /* the last dimension is checked too, again, unless it is zero */
            assert(level<sDIMEN_MAX);
            assert(sym!=NULL);
            if (arg[argidx].dim[level]!=0 && sym->dim.array.length!=arg[argidx].dim[level])
              error(47);          /* array sizes must match */
            else
              check_index_tagmismatch(sym->name,arg[argidx].idxtag[level],sym->x.tags.index,TRUE,0);
            append_constval(&arrayszlst,arg[argidx].name,sym->dim.array.length,level);
          } /* if */
          /* address already in PRI */
          check_tagmismatch_multiple(arg[argidx].tags,arg[argidx].numtags,lval.tag,-1);
          if (lval.tag!=0)
            append_constval(&taglst,arg[argidx].name,lval.tag,0);
          if (lval.sym!=NULL && (arg[argidx].usage & uCONST)==0)
            markusage(lval.sym,uWRITTEN);
          argidx++;               /* argument done */
          break;
        } /* switch */
        pushreg(sPRI);            /* store the function argument on the stack */
        markexpr(sPARM,NULL,0);   /* mark the end of a sub-expression */
        nest_stkusage++;
      } /* if */
      assert(arglist[argpos]!=ARG_UNHANDLED);
      nargs++;
      if (matchparanthesis) {
        close=matchtoken(')');
        if (!close)               /* if not paranthese... */
          if (!needtoken(','))    /* ...should be comma... */
            break;                /* ...but abort loop if neither */
      } else {
        close=!matchtoken(',');
        if (close) {              /* if not comma... */
          if (needtoken(tTERM)==1)/* ...must be end of statement */
            lexpush();            /* push again, because end of statement is analised later */
        } /* if */
      } /* if */
    } while (!close && freading && !matchtoken(tENDEXPR)); /* do */
  } /* if */
  /* check remaining function arguments (they may have default values) */
  for (argidx=0; arg[argidx].ident!=0 && arg[argidx].ident!=iVARARGS; argidx++) {
    if (arglist[argidx]==ARG_DONE)
      continue;                 /* already seen and handled this argument */
    /* in this first stage, we also skip the arguments with uSIZEOF and uTAGOF;
     * these are handled last
     */
    if ((arg[argidx].hasdefault & uSIZEOF)!=0 || (arg[argidx].hasdefault & uTAGOF)!=0) {
      assert(arg[argidx].ident==iVARIABLE);
      continue;
    } /* if */
    stgmark((char)(sEXPRSTART+argidx));/* mark beginning of new expression in stage */
    if (arg[argidx].hasdefault) {
      if (arg[argidx].ident==iREFARRAY) {
        short level;
        setdefarray(arg[argidx].defvalue.array.data,
                    arg[argidx].defvalue.array.size,
                    arg[argidx].defvalue.array.arraysize,
                    &arg[argidx].defvalue.array.addr,
                    (arg[argidx].usage & uCONST)!=0);
        if ((arg[argidx].usage & uCONST)==0) {
          heapalloc+=arg[argidx].defvalue.array.arraysize;
          nest_stkusage+=arg[argidx].defvalue.array.arraysize;
        } /* if */
        /* keep the lengths of all dimensions of a multi-dimensional default array */
        assert(arg[argidx].numdim>0);
        if (arg[argidx].numdim==1) {
          append_constval(&arrayszlst,arg[argidx].name,arg[argidx].defvalue.array.arraysize,0);
        } else {
          for (level=0; level<arg[argidx].numdim; level++) {
            assert(level<sDIMEN_MAX);
            append_constval(&arrayszlst,arg[argidx].name,arg[argidx].dim[level],level);
          } /* for */
        } /* if */
      } else if (arg[argidx].ident==iREFERENCE) {
        setheap(arg[argidx].defvalue.val);
        /* address of the value on the heap in PRI */
        heapalloc++;
        nest_stkusage++;
      } else {
        int dummytag=arg[argidx].tags[0];
        ldconst(arg[argidx].defvalue.val,sPRI);
        assert(arg[argidx].numtags>0);
        check_userop(NULL,arg[argidx].defvalue_tag,arg[argidx].tags[0],2,NULL,&dummytag);
        assert(dummytag==arg[argidx].tags[0]);
      } /* if */
      if (arg[argidx].defvalue_tag!=0)
        append_constval(&taglst,arg[argidx].name,arg[argidx].defvalue_tag,0);
      pushreg(sPRI);            /* store the function argument on the stack */
      markexpr(sPARM,NULL,0);   /* mark the end of a sub-expression */
      nest_stkusage++;
    } else {
      error(202,argidx);        /* argument count mismatch */
    } /* if */
    if (arglist[argidx]==ARG_UNHANDLED)
      nargs++;
    arglist[argidx]=ARG_DONE;
  } /* for */
  /* now a second loop to catch the arguments with default values that are
   * the "sizeof" or "tagof" of other arguments
   */
  for (argidx=0; arg[argidx].ident!=0 && arg[argidx].ident!=iVARARGS; argidx++) {
    constvalue *asz;
    cell array_sz;
    if (arglist[argidx]==ARG_DONE)
      continue;                 /* already seen and handled this argument */
    stgmark((char)(sEXPRSTART+argidx));/* mark beginning of new expression in stage */
    assert(arg[argidx].ident==iVARIABLE);           /* if "sizeof", must be single cell */
    /* if unseen, must be "sizeof" or "tagof" */
    assert((arg[argidx].hasdefault & uSIZEOF)!=0 || (arg[argidx].hasdefault & uTAGOF)!=0);
    if ((arg[argidx].hasdefault & uSIZEOF)!=0) {
      /* find the argument; if it isn't found, the argument's default value
       * was a "sizeof" of a non-array (a warning for this was already given
       * when declaring the function)
       */
      asz=find_constval(&arrayszlst,arg[argidx].defvalue.size.symname,
                        arg[argidx].defvalue.size.level);
      if (asz!=NULL) {
        array_sz=asz->value;
        if (array_sz==0)
          error(224,arg[argidx].name);    /* indeterminate array size in "sizeof" expression */
      } else {
        array_sz=1;
      } /* if */
    } else {
      asz=find_constval(&taglst,arg[argidx].defvalue.size.symname,
                        arg[argidx].defvalue.size.level);
      if (asz != NULL) {
        exporttag(asz->value);
        array_sz=asz->value | PUBLICTAG;  /* must be set, because it just was exported */
      } else {
        array_sz=0;
      } /* if */
    } /* if */
    ldconst(array_sz,sPRI);
    pushreg(sPRI);              /* store the function argument on the stack */
    markexpr(sPARM,NULL,0);
    nest_stkusage++;
    if (arglist[argidx]==ARG_UNHANDLED)
      nargs++;
    arglist[argidx]=ARG_DONE;
  } /* for */
  stgmark(sENDREORDER);         /* mark end of reversed evaluation */
  if (has_this) {
    call_slice_rt("__oop_pop_this",0);
    pushreg(sPRI);
    nest_stkusage++;
  }
  if (sym->is_inline_func) {
    capture_item_t *item;
    capture_item_t *cap_list = sym->mangled_sym ? sym->mangled_sym->capture_list : sym->capture_list;
    for (item = cap_list; item != NULL; item = item->next)
      nargs++;
  }
  if (sym->is_inline_func) {
    symbol *target_sym = sym->mangled_sym ? sym->mangled_sym : sym;
    pushval((cell)nargs*sizeof(cell));
    nest_stkusage++;
    ffcall(target_sym, itoh((ucell)target_sym->addr), nargs);
  } else if (has_this && vdisp_cls!=NULL && vdisp_method!=NULL) {
    int sub_ids[sMAX_CLASSES];
    symbol *sub_syms[sMAX_CLASSES];
    int sub_cnt=0;
    int ci, ncls=oop_get_class_count();
    for (ci=0; ci<ncls; ci++) {
      class_info_t *sub=oop_get_class_at(ci);
      if (sub!=NULL && !sub->is_interface && sub->id!=vdisp_cls->id && oop_is_subclass(sub->id,vdisp_cls->id)) {
        class_method_t *sm=oop_find_method(sub,vdisp_method);
        if (sm!=NULL) {
          symbol *ssym=findglb(sm->mangled,sGLOBAL);
          if (ssym!=NULL && ssym!=sym) {
            sub_ids[sub_cnt]=sub->id;
            sub_syms[sub_cnt]=ssym;
            sub_cnt++;
          }
        }
      }
    }
    if (vdisp_cls->is_interface && sub_cnt==0) {
      pushval((cell)nargs*sizeof(cell));
      nest_stkusage++;
      modstk((nargs+1)*(int)sizeof(cell));
      if (sc_status==statWRITE)
        error(4,vdisp_method);
    } else if (pc_vm_native && sub_cnt>0 && (!vdisp_cls->is_interface || sub_cnt>1)) {
      int vslot=oop_get_vtable_slot(vdisp_method);
      symbol *vtcall=findglb("__vm_vtable_call",sGLOBAL);
      for (ci=0; ci<sub_cnt; ci++) {
        if (sc_status!=statSKIP)
          markusage(sub_syms[ci],uREAD);
      }
      sc_need_slice_rt=TRUE;
      pushval((cell)vslot);
      nargs++;
      pushval((cell)nargs*sizeof(cell));
      nest_stkusage+=2;
      if (vtcall!=NULL && vtcall->ident==iFUNCTN) {
        ffcall(vtcall,NULL,nargs);
        if (sc_status!=statSKIP)
          markusage(vtcall,uREAD);
      }
    } else if (!pc_vm_native && vdisp_cls->is_interface && sub_cnt>1) {
      int lbl_done=getlabel();
      dereference();
      pushreg(sPRI);
      popreg(sALT);
      pushval((cell)nargs*sizeof(cell));
      nest_stkusage++;
      for (ci=0; ci<sub_cnt-1; ci++) {
        int lbl_next=getlabel();
        ldconst((cell)sub_ids[ci],sPRI);
        ob_eq();
        jmp_eq0(lbl_next);
        ffcall(sub_syms[ci],NULL,nargs);
        if (sc_status!=statSKIP)
          markusage(sub_syms[ci],uREAD);
        jumplabel(lbl_done);
        setlabel(lbl_next);
      }
      ffcall(sub_syms[sub_cnt-1],NULL,nargs);
      if (sc_status!=statSKIP)
        markusage(sub_syms[sub_cnt-1],uREAD);
      setlabel(lbl_done);
    } else if (!pc_vm_native && !vdisp_cls->is_interface && sub_cnt>0) {
      int lbl_done=getlabel();
      dereference();
      pushreg(sPRI);
      popreg(sALT);
      pushval((cell)nargs*sizeof(cell));
      nest_stkusage++;
      for (ci=0; ci<sub_cnt; ci++) {
        int lbl_next=getlabel();
        ldconst((cell)sub_ids[ci],sPRI);
        ob_eq();
        jmp_eq0(lbl_next);
        ffcall(sub_syms[ci],NULL,nargs);
        if (sc_status!=statSKIP)
          markusage(sub_syms[ci],uREAD);
        jumplabel(lbl_done);
        setlabel(lbl_next);
      }
      ffcall(sym,NULL,nargs);
      setlabel(lbl_done);
    } else if (vdisp_cls->is_interface && sub_cnt==1) {
      pushval((cell)nargs*sizeof(cell));
      nest_stkusage++;
      ffcall(sub_syms[0],NULL,nargs);
      if (sc_status!=statSKIP)
        markusage(sub_syms[0],uREAD);
    } else {
      if (pc_vm_native && (sym->flags & flagASYNC)!=0) {
        symbol *spawnsym=findglb("__vm_async_spawn",sGLOBAL);
        sc_need_slice_rt=TRUE;
        sc_need_async_rt=TRUE;
        stgwrite("\tpush.c .");
        stgwrite(sym->name);
        stgwrite("\n");
        code_idx+=opcodes(1)+opargs(1);
        nargs++;
        pushval((cell)nargs*sizeof(cell));
        nest_stkusage+=2;
        if (spawnsym!=NULL && spawnsym->ident==iFUNCTN) {
          ffcall(spawnsym,NULL,nargs);
          if (sc_status!=statSKIP)
            markusage(spawnsym,uREAD);
        }
      } else {
        pushval((cell)nargs*sizeof(cell));
        nest_stkusage++;
        ffcall(sym,NULL,nargs);
      }
    }
  } else {
    if (pc_vm_native && (sym->flags & flagASYNC)!=0) {
      symbol *spawnsym=findglb("__vm_async_spawn",sGLOBAL);
      sc_need_slice_rt=TRUE;
      sc_need_async_rt=TRUE;
      stgwrite("\tpush.c .");
      stgwrite(sym->name);
      stgwrite("\n");
      code_idx+=opcodes(1)+opargs(1);
      nargs++;
      pushval((cell)nargs*sizeof(cell));
      nest_stkusage+=2;
      if (spawnsym!=NULL && spawnsym->ident==iFUNCTN) {
        ffcall(spawnsym,NULL,nargs);
        if (sc_status!=statSKIP)
          markusage(spawnsym,uREAD);
      }
    } else {
      pushval((cell)nargs*sizeof(cell));
      nest_stkusage++;
      ffcall(sym, NULL, nargs);
    }
  }
  if (sc_status!=statSKIP && !(vdisp_cls!=NULL && vdisp_cls->is_interface)) {
    markusage(sym,uREAD);       /* do not mark as "used" when this call itself is skipped */
    if (sym->mangled_sym != NULL)
      markusage(sym->mangled_sym, uREAD);
  }
  if ((sym->usage & uNATIVE)!=0 &&sym->x.lib!=NULL)
    sym->x.lib->value += 1;     /* increment "usage count" of the library */
  modheap(-heapalloc*sizeof(cell));
  if (symret!=NULL)
    popreg(sPRI);               /* pop hidden parameter as function result */
  pc_sideeffect=TRUE;           /* assume functions carry out a side-effect */
  delete_consttable(&arrayszlst);     /* clear list of array sizes */
  delete_consttable(&taglst);   /* clear list of parameter tags */

  /* maintain max. amount of memory used */
  {
    long totalsize;
    totalsize=declared+decl_heap+1;   /* local variables & return value size,
                                       * +1 for PROC opcode */
    if (lval_result->ident==iREFARRAY)
      totalsize++;                    /* add hidden parameter (on the stack) */
    if ((sym->usage & uNATIVE)==0)
      totalsize++;                    /* add "call" opcode */
    totalsize+=nest_stkusage;
    assert(curfunc!=NULL);
    if (curfunc->x.stacksize<totalsize)
      curfunc->x.stacksize=totalsize;
    nest_stkusage-=nargs+heapalloc+1; /* stack/heap space, +1 for argcount param */
    /* if there is a syntax error in the script, the stack calculation is
     * probably incorrect; but we may not allow it to drop below zero
     */
    if (nest_stkusage<0)
      nest_stkusage=0;
  }

  /* scrap any arrays left on the heap, with the exception of the array that
   * this function has as a result (in other words, scrap all arrays on the
   * heap that caused by expressions in the function arguments)
   */
  assert(decl_heap>=locheap);
  modheap((locheap-decl_heap)*sizeof(cell));  /* remove heap space, so negative delta */
  decl_heap=locheap;
  nesting--;
}

/*  dbltest
 *
 *  Returns a non-zero value if lval1 an array and lval2 is not an array and
 *  the operation is addition or subtraction.
 *
 *  Returns the "shift" count (1 for 16-bit, 2 for 32-bit) to align a cell
 *  to an array offset.
 */
static int dbltest(void (*oper)(),value *lval1,value *lval2)
{
  if ((oper!=ob_add) && (oper!=ob_sub))
    return 0;
  if (lval1->ident!=iARRAY)
    return 0;
  if (lval2->ident==iARRAY)
    return 0;
  return sizeof(cell)/2;        /* 1 for 16-bit, 2 for 32-bit */
}

/*  commutative
 *
 *  Test whether an operator is commutative, i.e. x oper y == y oper x.
 *  Commutative operators are: +  (addition)
 *                             *  (multiplication)
 *                             == (equality)
 *                             != (inequality)
 *                             &  (bitwise and)
 *                             ^  (bitwise xor)
 *                             |  (bitwise or)
 *
 *  If in an expression, code for the left operand has been generated and
 *  the right operand is a constant and the operator is commutative, the
 *  precautionary "push" of the primary register is scrapped and the constant
 *  is read into the secondary register immediately.
 */
static int commutative(void (*oper)())
{
  return oper==ob_add || oper==os_mult
         || oper==ob_eq || oper==ob_ne
         || oper==ob_and || oper==ob_xor || oper==ob_or;
}

/*  constant
 *
 *  Generates code to fetch a number, a literal character (which is returned
 *  by lex() as a number as well) or a literal string (lex() stores the
 *  strings in the literal queue). If the operand was a number, it is stored
 *  in lval->constval.
 *
 *  The function returns 1 if the token was a constant or a string, 0
 *  otherwise.
 */
static int constant(value *lval)
{
  int tok,index,ident;
  cell val,item,cidx;
  char *st;
  symbol *sym;
  int cmptag=lval->cmptag;

  tok=lex(&val,&st);
  if (tok==tSYMBOL && (sym=findconst(st,&cmptag))!=0) {
    if (cmptag>1)
      error(91,sym->name);  /* ambiguity: multiple matching constants (different tags) */
    lval->constval=sym->addr;
    ldconst(lval->constval,sPRI);
    lval->ident=iCONSTEXPR;
    lval->tag=sym->tag;
    lval->sym=sym;
    markusage(sym,uREAD);
  } else if (tok==tNUMBER) {
    lval->constval=val;
    ldconst(lval->constval,sPRI);
    lval->ident=iCONSTEXPR;
  } else if (tok==tRATIONAL) {
    lval->constval=val;
    ldconst(lval->constval,sPRI);
    lval->ident=iCONSTEXPR;
    lval->tag=sc_rationaltag;
  } else if (tok==tSTRING) {
    /* lex() stores starting index of string in the literal table in 'val' */
    ldconst((val+glb_declared)*sizeof(cell),sPRI);
    lval->ident=iARRAY;         /* pretend this is a global array */
    lval->constval=val-litidx;  /* constval == the negative value of the
                                 * size of the literal array; using a negative
                                 * value distinguishes between literal arrays
                                 * and literal strings (this was done for
                                 * array assignment). */
  } else if (tok=='{') {
    int tag,lasttag=-1;
    val=litidx;
    do {
      /* cannot call constexpr() here, because "staging" is already turned
       * on at this point */
      assert(staging);
      stgget(&index,&cidx);     /* mark position in code generator */
      ident=expression(&item,&tag,NULL,FALSE);
      stgdel(index,cidx);       /* scratch generated code */
      if (ident!=iCONSTEXPR)
        error(8);               /* must be constant expression */
      if (lasttag<0)
        lasttag=tag;
      else
        check_tagmismatch(lasttag,tag,FALSE,-1);
      litadd(item);             /* store expression result in literal table */
    } while (matchtoken(','));
    if (!needtoken('}'))
      lexclr(FALSE);
    ldconst((val+glb_declared)*sizeof(cell),sPRI);
    lval->ident=iARRAY;         /* pretend this is a global array */
    lval->constval=litidx-val;  /* constval == the size of the literal array */
  } else {
    return FALSE;               /* no, it cannot be interpreted as a constant */
  } /* if */
  return TRUE;                  /* yes, it was a constant value */
}

