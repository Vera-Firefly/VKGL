/* VKGL (c) 2018 Dominik Witczak
 *
 * This code is licensed under MIT license (see LICENSE.txt for details)
 */
#include "OpenGL/backend/thread_pool.h"

OpenGL::ThreadPool::Task::Task(std::function<void()> in_callback_func,
                               EnkiTaskSetUniquePtr  in_enki_task_set_ptr)
    :m_callback_func              (in_callback_func),
     m_enki_task_set_ptr(std::move(in_enki_task_set_ptr) )
{
    FUN_ENTRY(DEBUG_DEPTH);
    
}

void OpenGL::ThreadPool::Task::handle_callback(uint32_t in_start,
                                               uint32_t in_end,
                                               uint32_t in_n_thread,
                                               void*    in_args_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    Task* task_ptr = reinterpret_cast<Task*>(in_args_ptr);

    vkgl_assert(in_start    == 0);
    vkgl_assert(in_end      == 1);
    vkgl_assert(in_args_ptr != nullptr);

    task_ptr->m_callback_func();

    // The scheduler marks this task complete after the callback returns.
    // Its task set must remain alive until that point.
}

OpenGL::ThreadPool::ThreadPool()
    :m_task_scheduler_ptr(nullptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* Stub */
}

OpenGL::ThreadPool::~ThreadPool()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    vkgl_assert(m_task_scheduler_ptr != nullptr);

    enkiWaitForAll         (m_task_scheduler_ptr);
    m_tasks.clear();
    enkiDeleteTaskScheduler(m_task_scheduler_ptr);
}

OpenGL::ThreadPoolUniquePtr OpenGL::ThreadPool::create()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    OpenGL::ThreadPoolUniquePtr result_ptr;

    result_ptr.reset(new OpenGL::ThreadPool() );

    vkgl_assert(result_ptr != nullptr);
    if (result_ptr != nullptr)
    {
        if (!result_ptr->init() )
        {
            result_ptr.reset();
        }
    }

    return result_ptr;
}

bool OpenGL::ThreadPool::init()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    bool result = false;

    m_task_scheduler_ptr = enkiNewTaskScheduler();
    vkgl_assert(m_task_scheduler_ptr != nullptr);

    enkiInitTaskScheduler(m_task_scheduler_ptr);

    result = true;
    return result;
}

void OpenGL::ThreadPool::submit_task(std::function<void()> in_callback)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    EnkiTaskSetUniquePtr enki_task_set_ptr;
    Task*                task_ptr          = nullptr;

    enki_task_set_ptr.reset(
        new EnkiTaskSet(m_task_scheduler_ptr,
                        OpenGL::ThreadPool::Task::handle_callback)
    );
    vkgl_assert(enki_task_set_ptr != nullptr);

    std::lock_guard<std::mutex> lock(m_tasks_mutex);
    for (auto it = m_tasks.begin(); it != m_tasks.end();)
    {
        if (enkiIsTaskSetComplete(m_task_scheduler_ptr, (*it)->get_enki_task_set_ptr()->get_enki_task_set_ptr()))
            it = m_tasks.erase(it);
        else
            ++it;
    }
    task_ptr = new Task(std::move(in_callback),
                        std::move(enki_task_set_ptr) );
    vkgl_assert(task_ptr != nullptr);
    m_tasks.emplace_back(task_ptr);
    enkiAddTaskSetArgs(m_task_scheduler_ptr, task_ptr->get_enki_task_set_ptr()->get_enki_task_set_ptr(), task_ptr, 1);
}
