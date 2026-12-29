// Stack probe that clang calls on i386 for functions with more than a page of locals.
// SPDX-License-Identifier: Apache-2.0
//
//   in:  eax = bytes wanted
//   out: esp = (esp before the call) - eax; everything but eax and flags is preserved
//
// Windows commits the stack one guard page at a time, so each page has to be touched in
// descending order before esp may move there.

	.intel_syntax noprefix
	.text
	.globl	__chkstk
	.p2align 4
__chkstk:
	test	eax, eax
	jnz	Lprobe
	ret			// otherwise the return address would be read from below esp

Lprobe:
	push	ecx
	lea	ecx, [esp + 8]	// esp before the call
	sub	ecx, eax	// the new esp
	jnc	Lwalk
	xor	ecx, ecx	// absurd size: walk down until the stack overflow is raised

Lwalk:
	mov	eax, esp
	and	eax, -4096	// this page is in use, the push above went there
Lnext:
	cmp	eax, ecx
	jbe	Ldone
	test	dword ptr [eax - 4], eax	// a read of the page's top is enough
	sub	eax, 4096
	jmp	Lnext

Ldone:
	mov	eax, ecx
	mov	ecx, dword ptr [esp]
	xchg	eax, esp	// eax now points at the saved ecx, the return address is above it
	push	dword ptr [eax + 4]
	ret
