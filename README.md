# 🧠 RISC-V Unix-like Operating System Kernel

> ECE 391 Operating Systems Project  
> Author: Siyuan Li， Tianna Tu 
> Architecture: RISC-V
> Language: C + RISC-V Assembly  

---

## 📌 Overview

This project implements a Unix-like operating system kernel targeting the RISC-V architecture.  
The kernel was built from scratch and supports multitasking, virtual memory, system calls, and interrupt handling.

The goal of the project was to understand low-level OS mechanisms including trap handling, context switching, and memory management.

---

## ✨ Features

- Preemptive multitasking (timer interrupt–driven)
- Virtual memory with paging
- System call interface
- Process management
- Trap and interrupt handling
- User program loading and execution
- Basic file system abstraction

---

## 🏗 System Architecture

### High-Level Design

User Program  
↓ (ECALL)  
System Call Layer  
↓  
Scheduler / Memory Manager  
↓  
Trap & Interrupt Handler  
↓  
RISC-V Hardware  

---
