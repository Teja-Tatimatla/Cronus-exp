#include <cm7.h>
#include <cronus/tasks.h>

#include <stdint.h>
#include <sys/types.h>
#include <kernel.h>

__itcm void wait_abort(tcb_t* t) {
  if(t == NULL || t->wait_head == NULL) {
    return;
  }

  if(t->ev_prev) {
    t->ev_prev->ev_next = t->ev_next;
  } else {
    *t->wait_head = t->ev_next;
  }

  if(t->ev_next) {
    t->ev_next->ev_prev = t->ev_prev;
  }

  t->ev_next = t->ev_prev = NULL;
  t->wait_head = NULL;
  t->wait_result = 0;
}

__itcm void wait_insert(tcb_t** head, tcb_t* t) {
  if(head == NULL || t == NULL) {
    return;
  }

  t->wait_head = head;

  tcb_t** pp = head;
  tcb_t*  prev = NULL;
  while(*pp && t->priority <= (*pp)->priority) {
    prev = *pp;
    pp = &(*pp)->ev_next;
  }

  t->ev_next = *pp;
  t->ev_prev = prev;
  if(*pp) {
    (*pp)->ev_prev = t;
  }
  *pp = t;
}

__itcm tcb_t* wait_pop_highest(tcb_t** head) {
  if(head == NULL) {
    return NULL;
  }

  tcb_t* t = *head;
  if(t) {
    *head = t->ev_next;
    if(*head) {
      (*head)->ev_prev = NULL;
    }
    t->ev_next = t->ev_prev = NULL;
    t->wait_head = NULL;
  }

  return t;
}

__itcm void wait_reprioritize(tcb_t* t, uint32_t new_p) {
  tcb_t** head = t->wait_head;
  if(*head == NULL) {
    t->priority = new_p;
    return;
  }

  if(t->ev_prev) {
    t->ev_prev->ev_next = t->ev_next;
  } else {
    *head = t->ev_next;
  }

  if(t->ev_next) {
    t->ev_next->ev_prev = t->ev_prev;
  }

  t->ev_next = t->ev_prev = NULL;
  t->priority = new_p;

  wait_insert(head, t);
}
