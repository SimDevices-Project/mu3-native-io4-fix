# Windows x64, amdaemon SDDT 1.50 only. All image references are RIP-relative.
.intel_syntax noprefix
.text
collect:
.set collect_rva,          0x2b80b7
.set classify_rva,         0xaf0000
.set clear_memory,         collect + 0x282476 - collect_rva
.set destroy_device_list,  collect + 0x53e188 - collect_rva
.set enum_interface,       collect + 0x53e1b8 - collect_rva
.set get_interface_detail, collect + 0x53e1c0 - collect_rva
.set get_class_devices,    collect + 0x53e1c8 - collect_rva
.set classify_path,        collect + classify_rva - collect_rva

.set path_bytes,  260 * 2
.set count_off,   32 * path_bytes
.set output_size, count_off + 2

# The preserved prologue saved RBX, RDI, RSI and zeroed the scratch area.
# RSI is the class GUID and RDI points to the caller's 32-path result.
    mov rcx, rdi
    xor edx, edx
    mov r8d, output_size
    call clear_memory
    mov rcx, rsi
    xor edx, edx
    xor r8d, r8d
    mov r9d, 0x12                   # DIGCF_PRESENT | DIGCF_DEVICEINTERFACE
    call qword ptr [rip + get_class_devices]
    mov rbx, rax
    cmp rax, -1
    je .Lfinish

# The original stack frame has room for all of these independent locals.
.set member_index,   0x38
.set preferred_count,0x3c
.set interface_data, 0x40              # SP_DEVICE_INTERFACE_DATA, 32 bytes
.set detail_data,    0x60              # DevicePath starts at offsetof = 4
    mov dword ptr [rsp + interface_data], 32
    mov dword ptr [rsp + detail_data], 8
.Lenumerate:
    lea rax, [rsp + interface_data]
    mov [rsp + 0x20], rax
    mov r9d, [rsp + member_index]
    mov r8, rsi
    xor edx, edx
    mov rcx, rbx
    call qword ptr [rip + enum_interface]
    test eax, eax
    jz .Lclose

    inc dword ptr [rsp + member_index]
    xor eax, eax
    mov [rsp + 0x20], rax
    mov [rsp + 0x28], rax
    mov r9d, 4 + path_bytes
    lea r8, [rsp + detail_data]
    lea rdx, [rsp + interface_data]
    mov rcx, rbx
    call qword ptr [rip + get_interface_detail]
    test eax, eax
    jz .Lenumerate                  # Removed interfaces and overlong paths
    lea r8, [rsp + preferred_count]
    lea rdx, [rsp + detail_data + 4]
    mov rcx, rdi
    call classify_path
    jmp .Lenumerate
.Lclose:
    mov rcx, rbx
    call qword ptr [rip + destroy_device_list]
.Lfinish:
    mov bl, [rdi + count_off]       # The original epilogue returns from BL.
    .org 0x2b817d - collect_rva, 0x90

# The installer splits the blob here. The helper and its constants move together.
# A normal CALL and volatile registers only allow standard leaf unwinding.
accept_path:
    mov [rsp + 8], rcx              # result
    mov [rsp + 16], rdx             # original path, including original casing
    mov [rsp + 24], r8              # number of preferred candidates
    mov r9, rdx
    lea r11, [rdx + path_bytes]
.Lcheck_path:
    cmp word ptr [r9], 0
    je .Lprefix
    add r9, 2
    cmp r9, r11
    jb .Lcheck_path
    ret                             # Never truncate an unterminated path.

# Read only the hardware ID between the first two '#' characters. The rest
# contains instance-specific text and the class GUID, never VID/PID evidence.
.Lprefix:
    movzx eax, word ptr [rdx]
    add rdx, 2
    test eax, eax
    jz .Lreturn
    cmp eax, '#'
    jne .Lprefix
    xor r10d, r10d                  # matched hardware ID fields
.Ltoken:
    lea r8, [rip + .Lfields]
.Lfield:
    movzx r11d, byte ptr [r8]
    test r11d, r11d
    jz .Lnext_token
    xor ecx, ecx
.Lcompare:
    movzx eax, word ptr [rdx + rcx * 2]
    cmp eax, 'A'
    jb .Lcase_done
    cmp eax, 'Z'
    ja .Lcase_done
    or eax, 0x20
.Lcase_done:
    movzx r9d, byte ptr [r8 + rcx + 2]
    cmp eax, r9d
    jne .Lnext_field
    inc ecx
    cmp ecx, r11d
    jb .Lcompare
    movzx eax, word ptr [rdx + rcx * 2]
    test eax, eax
    jz .Lmatched
    cmp eax, '#'
    je .Lmatched
    cmp eax, '&'
    jne .Lnext_field
.Lmatched:
    or r10b, [r8 + 1]
    jmp .Lnext_token
.Lnext_field:
    lea r8, [r8 + r11 + 2]
    jmp .Lfield
.Lnext_token:
    movzx eax, word ptr [rdx]
    add rdx, 2
    cmp eax, '&'
    je .Ltoken
    test eax, eax
    jz .Lrank
    cmp eax, '#'
    jne .Lnext_token

.Lrank:
    test r10b, 1
    jz .Lreturn
    mov r8, [rsp + 8]
    movzx r9d, byte ptr [r8 + count_off]
    cmp r10b, 15
    je .Lpreferred
    cmp r9d, 32
    jae .Lreturn
    imul ecx, r9d, path_bytes
    add rcx, r8
    inc byte ptr [r8 + count_off]
    jmp .Lcopy

# Insert after earlier preferred collections; shift only lower-priority entries.
.Lpreferred:
    mov r11, [rsp + 24]
    movzx ecx, byte ptr [r11]
    cmp ecx, 32
    jae .Lreturn
    inc byte ptr [r11]
    cmp r9d, 32
    jb .Lgrow
    dec r9d                         # Drop just the last ordinary candidate.
    jmp .Linsert
.Lgrow:
    inc byte ptr [r8 + count_off]
.Linsert:
    imul ecx, ecx, path_bytes
    add rcx, r8                     # insertion slot
    imul r9d, r9d, path_bytes
    add r9, r8                      # end of entries that must move
.Lshift:
    cmp r9, rcx
    jbe .Lcopy
    sub r9, 8
    mov rax, [r9]
    mov [r9 + path_bytes], rax
    jmp .Lshift
.Lcopy:
    mov rdx, [rsp + 16]
    mov r8d, path_bytes / 2
.Lcopy_word:
    movzx eax, word ptr [rdx]
    mov [rcx], ax
    test eax, eax
    jz .Lpad                        # Reuse the terminator to zero the remainder.
    add rdx, 2
.Lpad:
    add rcx, 2
    dec r8d
    jnz .Lcopy_word
.Lreturn:
    ret

.Lfields:
    .byte 8, 1
    .ascii "vid_0ca3"
    .byte 8, 2
    .ascii "pid_0021"
    .byte 5, 4
    .ascii "mi_04"
    .byte 5, 8
    .ascii "col01"
    .byte 0
    .balign 16, 0
